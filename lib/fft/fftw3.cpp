#include "fft/factory.h"

#include <fftw3.h>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>

namespace dsplib::internal {
namespace {

#ifdef DSPLIB_USE_FLOAT32
#define DSP_FFTW FFTW_MANGLE_FLOAT
#else
#define DSP_FFTW FFTW_MANGLE_DOUBLE
#endif

using Plan = DSP_FFTW(plan);
using Complex = DSP_FFTW(complex);
static_assert(std::is_standard_layout_v<cmplx_t>);
static_assert(offsetof(cmplx_t, re) == 0 && offsetof(cmplx_t, im) == sizeof(real_t));
static_assert(alignof(cmplx_t) >= alignof(Complex));
static_assert(sizeof(cmplx_t) == sizeof(Complex));

std::mutex planner_mutex;

Complex* as_complex(cmplx_t* data) {
    return reinterpret_cast<Complex*>(data);
}

template<typename T, typename U>
bool overlaps(const span_t<T>& x, const mut_span_t<U>& r) {
    const auto less = std::less<const void*>{};
    return less(x.data(), r.data() + r.size()) && less(r.data(), x.data() + x.size());
}

// FFTW's new-array API requires the alignment and aliasing used during planning.
// Only the unaligned fallback disables SIMD. Neither plan retains user buffers.
class Plans
{
public:
    enum class Layout { Separate, Inplace, Real };

    template<typename Factory>
    Plans(int n, Layout layout, Factory make) {
        DSPLIB_ASSERT(n > 0, "FFT size must be positive");
        std::lock_guard<std::mutex> lock(planner_mutex);
        using Buffer = std::unique_ptr<Complex, decltype(&DSP_FFTW(free))>;
        Buffer in(DSP_FFTW(alloc_complex)(size_t(n) + 1), DSP_FFTW(free));
        Buffer out(DSP_FFTW(alloc_complex)(size_t(n) + 1), DSP_FFTW(free));
        DSPLIB_ASSERT(in && out, "FFTW planning allocation failed");
        auto* x = in.get();
        auto* y = out.get();
        alignment_ = DSP_FFTW(alignment_of)(*x);
        shifted_ = DSP_FFTW(alignment_of)(x[1]);
        variants_[0] = make(x, y, FFTW_MEASURE);
        DSPLIB_ASSERT(variants_[0], "FFTW plan creation failed");
        fallback_ = make(x, y, FFTW_ESTIMATE | FFTW_UNALIGNED);
        if (!fallback_) {
            DSP_FFTW(destroy_plan)(variants_[0]);
            DSPLIB_THROW("FFTW unaligned plan creation failed");
        }
        // A slice starting one complex sample later can still use SIMD on
        // some stages. Plan those common offsets without repeating MEASURE.
        if (shifted_ != alignment_ && layout != Layout::Real) {
            if (layout == Layout::Separate) {
                variants_[1] = make(x + 1, y, FFTW_ESTIMATE);
                variants_[2] = make(x, y + 1, FFTW_ESTIMATE);
            }
            variants_[3] = make(x + 1, y + 1, FFTW_ESTIMATE);
        }
    }

    Plans(const Plans&) = delete;
    Plans& operator=(const Plans&) = delete;

    ~Plans() {
        std::lock_guard<std::mutex> lock(planner_mutex);
        for (auto plan : variants_) {
            if (plan) {
                DSP_FFTW(destroy_plan)(plan);
            }
        }
        DSP_FFTW(destroy_plan)(fallback_);
    }

    Plan select(const real_t* in, real_t* out) const {
        const int a = DSP_FFTW(alignment_of)(const_cast<real_t*>(in));
        const int b = DSP_FFTW(alignment_of)(out);
        if (a == alignment_ && b == alignment_) {
            return variants_[0];
        }
        if ((a == alignment_ || a == shifted_) && (b == alignment_ || b == shifted_)) {
            const int index = (a != alignment_) + 2 * (b != alignment_);
            if (variants_[index]) {
                return variants_[index];
            }
        }
        return fallback_;
    }

private:
    int alignment_;
    int shifted_;
    Plan variants_[4]{}; // bit 0: shifted input, bit 1: shifted output
    Plan fallback_;
};

class FFTWPlanC final : public FftPlanC
{
public:
    // TODO: Allow callers to specialize the plan for a buffer layout at construction.
    explicit FFTWPlanC(int n, int sign)
      : n_(n)
      , sign_(sign)
      , separate_(n, Plans::Layout::Separate, [=](Complex* in, Complex* out, unsigned flags) {
          return DSP_FFTW(plan_dft_1d)(n, in, out, sign, flags | FFTW_PRESERVE_INPUT);
      })
      , scale_(sign == FFTW_FORWARD ? 1 : real_t(1) / n) {
    }

    arr_cmplx solve(span_cmplx x) const override {
        arr_cmplx result(n_);
        solve(x, result);
        return result;
    }

    void solve(span_cmplx x, mut_span_t<cmplx_t> r) const override {
        DSPLIB_ASSERT(x.size() == n_ && r.size() == n_, "FFT buffers must have size n");
        if (overlaps(x, r)) {
            solve_inplace(x, r);
            return;
        }

        // FFTW takes a mutable pointer even for FFTW_PRESERVE_INPUT.
        auto* in = as_complex(const_cast<cmplx_t*>(x.data()));
        auto* out = as_complex(r.data());
        DSP_FFTW(execute_dft)(separate_.select(&x[0].re, &r[0].re), in, out);
        if (scale_ != 1) {
            r *= scale_;
        }
    }

    void solve(inplace_cmplx inp) const override {
        auto x = inp.get();
        DSPLIB_ASSERT(x.size() == n_, "inplace FFT buffer must have size n");
        solve_inplace(x, x);
    }

    int size() const noexcept override {
        return n_;
    }

private:
    void solve_inplace(span_cmplx x, mut_span_t<cmplx_t> r) const {
        std::call_once(inplace_once_, [this] {
            inplace_.emplace(n_, Plans::Layout::Inplace, [this](Complex* in, Complex*, unsigned flags) {
                return DSP_FFTW(plan_dft_1d)(n_, in, in, sign_, flags);
            });
        });

        // Move overlapping input only after planning has succeeded.
        if (x.data() != r.data()) {
            r.assign(x);
        }
        auto* data = as_complex(r.data());
        DSP_FFTW(execute_dft)(inplace_->select(&r[0].re, &r[0].re), data, data);
        if (scale_ != 1) {
            r *= scale_;
        }
    }

    const int n_;
    const int sign_;
    Plans separate_;
    mutable std::once_flag inplace_once_;
    mutable std::optional<Plans> inplace_;
    const real_t scale_;
};

class FFTWPlanR final : public FftPlanR
{
public:
    explicit FFTWPlanR(int n)
      : n_(n)
      , plans_(n, Plans::Layout::Real, [=](Complex* in, Complex* out, unsigned flags) {
          return DSP_FFTW(plan_dft_r2c_1d)(n, *in, out, flags | FFTW_PRESERVE_INPUT);
      }) {
    }

    arr_cmplx solve(span_real x) const override {
        arr_cmplx result(n_);
        solve(x, result);
        return result;
    }

    void solve(span_real x, mut_span_t<cmplx_t> r) const override {
        DSPLIB_ASSERT(x.size() == n_ && r.size() == n_, "real FFT buffers must have size n");
        DSPLIB_ASSERT(!overlaps(x, r), "real FFT buffers must be disjoint");
        auto* in = const_cast<real_t*>(x.data());
        auto* out = as_complex(r.data());
        DSP_FFTW(execute_dft_r2c)(plans_.select(in, &r[0].re), in, out);
        // dsplib returns the full Hermitian spectrum.
        for (int i = 1; i <= (n_ - 1) / 2; ++i) {
            r[n_ - i] = r[i].conj();
        }
    }

    int size() const noexcept override {
        return n_;
    }

private:
    const int n_;
    Plans plans_;
};

class IFFTWPlanR final : public IfftPlanR
{
public:
    explicit IFFTWPlanR(int n)
      : n_(n)
      , plans_(n, Plans::Layout::Real, [=](Complex* in, Complex* out, unsigned flags) {
          return DSP_FFTW(plan_dft_c2r_1d)(n, in, *out, flags | FFTW_PRESERVE_INPUT);
      }) {
    }

    arr_real solve(span_cmplx x) const override {
        arr_real result(n_);
        solve(x, result);
        return result;
    }

    void solve(span_cmplx x, mut_span_t<real_t> r) const override {
        DSPLIB_ASSERT(x.size() == n_ || x.size() == n_ / 2 + 1, "input size must be n or n/2+1");
        DSPLIB_ASSERT(r.size() == n_, "real IFFT output must have size n");
        DSPLIB_ASSERT(!overlaps(x, r), "real IFFT buffers must be disjoint");
        auto* in = as_complex(const_cast<cmplx_t*>(x.data()));
        DSP_FFTW(execute_dft_c2r)(plans_.select(&x[0].re, r.data()), in, r.data());
        r *= real_t(1) / n_;
    }

    int size() const noexcept override {
        return n_;
    }

private:
    const int n_;
    Plans plans_;
};

#undef DSP_FFTW
}   // namespace

std::shared_ptr<FftPlanC> get_fft_plan(int n) {
    return std::make_shared<FFTWPlanC>(n, FFTW_FORWARD);
}

std::shared_ptr<FftPlanR> get_rfft_plan(int n) {
    return std::make_shared<FFTWPlanR>(n);
}

std::shared_ptr<IfftPlanC> get_ifft_plan(int n) {
    return std::make_shared<FFTWPlanC>(n, FFTW_BACKWARD);
}

std::shared_ptr<IfftPlanR> get_irfft_plan(int n) {
    return std::make_shared<IFFTWPlanR>(n);
}

}   // namespace dsplib::internal
