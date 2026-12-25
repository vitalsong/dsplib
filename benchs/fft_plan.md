# FFTW plan benchmarks

These benchmarks use the public dsplib API and exclude allocation of the caller's
buffers and plan creation. Each forward iteration executes one complex FFT.
The second argument is the input offset in complex samples. Each pair iteration
executes a forward transform and a normalized inverse. The complex pair uses
the same array for both transforms. The real pair uses a full Hermitian spectrum.

## Reproduce

Run from the dsplib root. The following example builds the same benchmark source
against the previous implementation and the current checkout. The baseline uses
a temporary export of commit 474fb0e. The benchmark target uses the dependencies
from the repository's existing CMake configuration.

```bash
set -e
tmp=$(mktemp -d)
mkdir "$tmp/old"
git archive 474fb0e | tar -x -C "$tmp/old"
cp benchs/{CMakeLists.txt,fft_plan.cpp} "$tmp/old/benchs/"
for bits in 32 64; do
    fp32=OFF
    if [ "$bits" = 32 ]; then fp32=ON; fi
    for version in old new; do
        src=.
        if [ "$version" = old ]; then src="$tmp/old"; fi
        b="$tmp/$version-$bits"
        cmake -S "$src" -B "$b" -DCMAKE_BUILD_TYPE=Release \
            -DDSPLIB_BUILD_BENCHS=ON -DDSPLIB_FFT_BACKEND=fftw \
            -DDSPLIB_USE_FLOAT32="$fp32"
        cmake --build "$b" --target dsplib-benchs -j 4
        "$b/benchs/dsplib-benchs" --benchmark_filter='^BM_Plan' \
            --benchmark_min_time=0.08 --benchmark_repetitions=3 \
            --benchmark_report_aggregates_only=true \
            --benchmark_out="$b/results.json" --benchmark_out_format=json
    done
done
echo "$tmp"
```

For correctness checks enable DSPLIB_BUILD_TESTS, build dsplib-test and run
`tests/dsplib-test --gtest_filter='FFTWPlan.*'` from the new build directory.

## Measurements

Intel Core i5-13600KF, Linux x86-64, GCC 13.3, Release, FFTW 3.3.10,
Google Benchmark 1.7.0. Median CPU time in microseconds, three repetitions.
The baseline linked the same benchmark source to the saved original static
library. Each precision used the same logical CPU for both versions (4 for
FP32, 6 for FP64). CPU frequency scaling was enabled. Runs on different cores
overlapped, so small differences can reflect system load or FFTW plan selection.

The direct paths use FFTW's [new-array execution interface](https://www.fftw.org/fftw3_doc/New_002darray-Execute-Functions.html).
A complex plan prepares separate and in-place variants up front. At N = 20480,
a single cold forward plan construction took 0.30 → 0.87 s for FP32 and
0.42 → 1.24 s for FP64. Reuse plans when measuring steady-state performance.
Exact input/output aliasing selects the in-place plan. Partially overlapping
complex spans require one overlap-safe move into the output first.

### FP32

| Transform | N | Before, µs | After, µs | Speedup |
|---|---:|---:|---:|---:|
| Forward | 2560 | 3.40 | 1.89 | 1.80× |
| Forward | 20480 | 33.07 | 20.88 | 1.58× |
| Forward | 163840 | 429.94 | 262.43 | 1.64× |
| Forward | 655360 | 3255.83 | 1981.88 | 1.64× |
| Forward, offset 1 | 2560 | 3.43 | 1.97 | 1.74× |
| Forward, offset 1 | 20480 | 33.00 | 33.63 | 0.98× |
| Forward, offset 1 | 163840 | 425.55 | 382.04 | 1.11× |
| Forward, offset 1 | 655360 | 3485.92 | 3137.40 | 1.11× |
| Complex in-place pair | 2560 | 6.57 | 4.61 | 1.43× |
| Complex in-place pair | 20480 | 65.79 | 53.03 | 1.24× |
| Complex in-place pair | 163840 | 863.84 | 633.64 | 1.36× |
| Complex in-place pair | 655360 | 6124.06 | 3018.34 | 2.03× |
| Real pair | 2560 | 4.75 | 3.75 | 1.27× |
| Real pair | 20480 | 49.10 | 37.58 | 1.31× |
| Real pair | 163840 | 536.42 | 383.26 | 1.40× |
| Real pair | 655360 | 4003.75 | 2367.94 | 1.69× |

### FP64

| Transform | N | Before, µs | After, µs | Speedup |
|---|---:|---:|---:|---:|
| Forward | 2560 | 6.00 | 3.45 | 1.74× |
| Forward | 20480 | 62.07 | 39.16 | 1.59× |
| Forward | 163840 | 933.53 | 566.83 | 1.65× |
| Forward | 655360 | 5962.89 | 3210.15 | 1.86× |
| Forward, offset 1 | 2560 | 6.05 | 3.60 | 1.68× |
| Forward, offset 1 | 20480 | 62.76 | 39.03 | 1.61× |
| Forward, offset 1 | 163840 | 911.62 | 666.71 | 1.37× |
| Forward, offset 1 | 655360 | 5958.17 | 3639.82 | 1.64× |
| Complex in-place pair | 2560 | 12.19 | 8.43 | 1.45× |
| Complex in-place pair | 20480 | 127.34 | 91.56 | 1.39× |
| Complex in-place pair | 163840 | 1890.73 | 1039.46 | 1.82× |
| Complex in-place pair | 655360 | 11222.16 | 6185.18 | 1.81× |
| Real pair | 2560 | 6.61 | 4.85 | 1.36× |
| Real pair | 20480 | 72.70 | 47.93 | 1.52× |
| Real pair | 163840 | 914.01 | 614.69 | 1.49× |
| Real pair | 655360 | 6391.64 | 4016.37 | 1.59× |
