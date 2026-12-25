#include "tests_common.h"
#include "fft/factory.h"

#include <cmath>
#include <complex>
#include <future>
#include <limits>

using namespace dsplib;

namespace {
constexpr real_t tolerance = 64 * std::numeric_limits<real_t>::epsilon();

// An impulse away from zero checks the sign and every frequency bin independently.
arr_cmplx shifted_impulse_dft(int n) {
    arr_cmplx expected(n);
    for (int i = 0; i < n; ++i) {
        double angle = -2 * std::acos(-1.) * i / n;
        expected[i] = cmplx_t(real_t(std::cos(angle)), real_t(std::sin(angle)));
    }
    return expected;
}

TEST(FFTWPlan, ComplexBuffers) {
    for (int n : {17, 64, 75, 2560}) {
        auto f = internal::get_fft_plan(n);
        auto g = internal::get_ifft_plan(n);
        const auto expected = shifted_impulse_dft(n);
        for (int src : {0, 1}) {
            for (int dst : {0, 1}) {
                SCOPED_TRACE(::testing::Message() << n << " offsets " << src << ", " << dst);
                arr_cmplx x(n + 2), y(n + 2);
                x[src + 1] = 1;
                const auto original = x;
                y[n + dst] = 42;
                mut_span_t<cmplx_t> input(x.data() + src, n), output(y.data() + dst, n);
                f->solve(input, output);
                ASSERT_EQ_ARR_CMPLX(output, expected, tolerance);
                ASSERT_EQ_ARR_CMPLX(x, original, 0);
                ASSERT_CMPLX_EQ(y[n + dst], cmplx_t(42));
                const auto saved = y;
                g->solve(output, input);
                ASSERT_EQ_ARR_CMPLX(y, saved, 0);
                ASSERT_EQ_ARR_CMPLX(x, original, tolerance);

                input.assign(span_cmplx(original.data() + src, n));
                f->solve(inplace(input));
                ASSERT_EQ_ARR_CMPLX(input, expected, tolerance * 2);
                g->solve(inplace(input));
                ASSERT_EQ_ARR_CMPLX(x, original, tolerance);
            }
        }
        arr_cmplx impulse(n);
        impulse[1] = 1;
        ASSERT_EQ_ARR_CMPLX(f->solve(impulse), expected, tolerance);
        ASSERT_EQ_ARR_CMPLX(g->solve(expected), impulse, tolerance);
    }
}

TEST(FFTWPlan, ComplexReferenceDft) {
    constexpr int n = 37;
    arr_cmplx x(n), reference(n), result(n);
    for (int i = 0; i < n; ++i) {
        x[i] = cmplx_t(real_t(i % 5 - 2) / 8, real_t(i % 7 - 3) / 8);
    }
    for (int k = 0; k < n; ++k) {
        std::complex<double> sum{};
        for (int j = 0; j < n; ++j) {
            sum += std::complex<double>(x[j].re, x[j].im) * std::polar(1., -2 * std::acos(-1.) * k * j / n);
        }
        reference[k] = cmplx_t(real_t(sum.real()), real_t(sum.imag()));
    }
    const auto original = x;
    auto f = internal::get_fft_plan(n);
    auto g = internal::get_ifft_plan(n);
    f->solve(x, result);
    ASSERT_EQ_ARR_CMPLX(x, original, 0);
    ASSERT_EQ_ARR_CMPLX(result, reference, tolerance * n);
    f->solve(inplace(x));
    ASSERT_EQ_ARR_CMPLX(x, reference, tolerance * n);
    g->solve(inplace(x));
    ASSERT_EQ_ARR_CMPLX(x, original, tolerance);
}

TEST(FFTWPlan, ConcurrentFirstInplace) {
    constexpr int n = 75;
    auto plan = internal::get_fft_plan(n);
    const auto expected = shifted_impulse_dft(n);
    std::promise<void> start;
    auto ready = start.get_future().share();
    auto run = [&](int offset) {
        arr_cmplx x(n + offset);
        x[offset + 1] = 1;
        mut_span_t<cmplx_t> data(x.data() + offset, n);
        ready.wait();
        plan->solve(inplace(data));
        return x;
    };
    auto first = std::async(std::launch::async, run, 0);
    auto second = std::async(std::launch::async, run, 1);
    start.set_value();
    const auto aligned = first.get();
    const auto shifted = second.get();
    ASSERT_EQ_ARR_CMPLX(aligned, expected, tolerance);
    ASSERT_EQ_ARR_CMPLX(span_cmplx(shifted.data() + 1, n), expected, tolerance);
}

TEST(FFTWPlan, OverlappingComplexBuffers) {
    constexpr int n = 64;
    auto f = internal::get_fft_plan(n);
    auto g = internal::get_ifft_plan(n);
    for (int src : {0, 1, n - 1, n}) {
        for (int dst : {0, 1, n - 1, n}) {
            arr_cmplx storage(2 * n);
            storage[src + 1] = 1;
            mut_span_t<cmplx_t> result(storage.data() + dst, n);
            f->solve(span_cmplx(storage.data() + src, n), result);
            ASSERT_EQ_ARR_CMPLX(result, shifted_impulse_dft(n), tolerance);
            mut_span_t<cmplx_t> restored(storage.data() + src, n);
            g->solve(result, restored);
            arr_cmplx impulse(n);
            impulse[1] = 1;
            ASSERT_EQ_ARR_CMPLX(restored, impulse, tolerance);
        }
    }
}

TEST(FFTWPlan, RealBuffers) {
    for (int n : {1, 2, 17, 64, 75, 2560}) {
        auto f = internal::get_rfft_plan(n);
        auto g = internal::get_irfft_plan(n);
        for (int offset : {0, 1, 2, 3}) {
            SCOPED_TRACE(::testing::Message() << n << " offset " << offset);
            arr_real x(n + offset), y(n + offset);
            x[offset + (n > 1 ? 1 : 0)] = 1;
            const auto original = x;
            arr_cmplx spectrum(n + offset);
            mut_span_t<cmplx_t> output(spectrum.data() + offset, n);
            span_real input(x.data() + offset, n);
            f->solve(input, output);
            ASSERT_EQ_ARR_REAL(x, original, 0);
            ASSERT_EQ_ARR_CMPLX(output, shifted_impulse_dft(n), tolerance);
            ASSERT_EQ_ARR_CMPLX(f->solve(input), output, tolerance);
            const auto saved = spectrum;
            for (int size : {n, n / 2 + 1}) {
                arr_cmplx storage(size + offset);
                mut_span_t<cmplx_t> bins(storage.data() + offset, size);
                bins.assign(span_cmplx(output.data(), size));
                g->solve(bins, mut_span_t<real_t>(y.data() + offset, n));
                ASSERT_EQ_ARR_REAL(y, original, tolerance);
                ASSERT_EQ_ARR_REAL(g->solve(bins), input, tolerance);
                ASSERT_EQ_ARR_CMPLX(bins, span_cmplx(saved.data() + offset, size), 0);
            }
        }
    }
}

#ifndef DSPLIB_NO_EXCEPTIONS
TEST(FFTWPlan, RealOverlap) {
    arr_cmplx x(1);
    mut_span_t<real_t> component(&x[0].im, 1);
    EXPECT_THROW(internal::get_rfft_plan(1)->solve(component, x), std::runtime_error);
    EXPECT_THROW(internal::get_irfft_plan(1)->solve(x, component), std::runtime_error);
}

TEST(FFTWPlan, InvalidSizes) {
    EXPECT_THROW(internal::get_ifft_plan(0), std::runtime_error);
    arr_cmplx x(32), short_x(31);
    arr_real r(32), short_r(31);
    auto f = internal::get_fft_plan(32);
    EXPECT_THROW(f->solve(short_x, x), std::runtime_error);
    EXPECT_THROW(f->solve(x, short_x), std::runtime_error);
    EXPECT_THROW(f->solve(inplace(short_x)), std::runtime_error);
    EXPECT_THROW(internal::get_rfft_plan(32)->solve(short_r, x), std::runtime_error);
    EXPECT_THROW(internal::get_rfft_plan(32)->solve(r, short_x), std::runtime_error);
    EXPECT_THROW(internal::get_irfft_plan(32)->solve(short_x, r), std::runtime_error);
    EXPECT_THROW(internal::get_irfft_plan(32)->solve(x, short_r), std::runtime_error);
}
#endif
}   // namespace
