#include <benchmark/benchmark.h>
#include <dsplib/fft.h>
#include <dsplib/ifft.h>

using namespace dsplib;

namespace {

// Offset one complex sample exercises a shifted alignment class on FP32/SSE.
void BM_PlanForward(benchmark::State& state) {
    const int n = int(state.range(0));
    const int offset = int(state.range(1));
    arr_cmplx x(n + offset), y(n);
    x[offset] = 1;
    auto plan = fft_plan_c(n);
    const span_cmplx input(x.data() + offset, n);
    for (auto _ : state) {
        plan->solve(input, y);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * n);
}

// A normalized inverse keeps magnitudes bounded across iterations.
void BM_PlanInplacePair(benchmark::State& state) {
    const int n = int(state.range(0));
    arr_cmplx x(n);
    x[0] = 1;
    auto f = fft_plan_c(n);
    auto g = ifft_plan_c(n);

    // Initialize both lazy FFTW in-place plans before timing.
    f->solve(inplace(x));
    g->solve(inplace(x));

    for (auto _ : state) {
        f->solve(inplace(x));
        g->solve(inplace(x));
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(2 * state.iterations() * n);
}

void BM_PlanRealPair(benchmark::State& state) {
    const int n = int(state.range(0));
    arr_real x(n), y(n);
    arr_cmplx spectrum(n);
    x[0] = 1;
    auto f = fft_plan_r(n);
    auto g = ifft_plan_r(n);
    for (auto _ : state) {
        f->solve(x, spectrum);
        g->solve(spectrum, y);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(2 * state.iterations() * n);
}

BENCHMARK(BM_PlanForward)->ArgsProduct({{2560, 20480, 163840, 655360}, {0, 1}});
BENCHMARK(BM_PlanInplacePair)->Arg(2560)->Arg(20480)->Arg(163840)->Arg(655360);
BENCHMARK(BM_PlanRealPair)->Arg(2560)->Arg(20480)->Arg(163840)->Arg(655360);
}   // namespace
