#include "m2m/audio/Fft.h"
#include "m2m/audio/MathUtil.h"

#include <cmath>
#include <cstddef>
#include <numbers>

namespace m2m
{

namespace
{
    std::size_t idx (int i) noexcept { return static_cast<std::size_t> (i); }
}

void Fft::prepare (int size)
{
    n = nextPowerOfTwo (size < 2 ? 2 : size);
    m = n / 2;

    int bits = 0;
    while ((1 << bits) < m)
        ++bits;

    bitRev.assign (idx (m), 0);
    for (int i = 0; i < m; ++i)
    {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b))
                r |= 1 << (bits - 1 - b);
        bitRev[idx (i)] = r;
    }

    const double twoPi = 2.0 * std::numbers::pi;

    // Twiddles per stage (len = 2, 4, ..., m), contiguous: stage `half`
    // starts at index half - 1, entry k = e^{-2 pi i k / (2 half)}
    // = e^{-2 pi i (k m / (2 half)) / m} (the same value for every stage
    // that uses it).
    stageRe.assign (idx (m > 1 ? m - 1 : 1), 1.0f);
    stageIm.assign (stageRe.size(), 0.0f);
    for (int half = 1; half < m; half <<= 1)
    {
        const int step = m / (2 * half);
        for (int k = 0; k < half; ++k)
        {
            const double a = -twoPi * (k * step) / m;
            stageRe[idx (half - 1 + k)] = static_cast<float> (std::cos (a));
            stageIm[idx (half - 1 + k)] = static_cast<float> (std::sin (a));
        }
    }

    splitRe.assign (idx (m + 1), 0.0f);
    splitIm.assign (idx (m + 1), 0.0f);
    for (int k = 0; k <= m; ++k)
    {
        const double a = -twoPi * k / n;
        splitRe[idx (k)] = static_cast<float> (std::cos (a));
        splitIm[idx (k)] = static_cast<float> (std::sin (a));
    }

    workRe.assign (idx (m), 0.0f);
    workIm.assign (idx (m), 0.0f);
    magRe.assign (idx (m + 1), 0.0f);
    magIm.assign (idx (m + 1), 0.0f);
}

namespace
{
    /** One radix-2 stage over a group: a[k], b[k] <- a[k] +/- w[k] b[k].
        Restrict pointers and contiguous twiddles let the compiler vectorise
        it; every lane does the same IEEE operations as the scalar code (no
        FMA: -ffp-contract=off / MSVC /fp:precise), so results are identical. */
    inline void butterflyRun (float* __restrict ar, float* __restrict ai, float* __restrict br,
                              float* __restrict bi, const float* __restrict wr, const float* __restrict wi,
                              int half) noexcept
    {
        for (int k = 0; k < half; ++k)
        {
            const float xr = br[k] * wr[k] - bi[k] * wi[k];
            const float xi = br[k] * wi[k] + bi[k] * wr[k];
            br[k] = ar[k] - xr;
            bi[k] = ai[k] - xi;
            ar[k] += xr;
            ai[k] += xi;
        }
    }
}

void Fft::butterflies (float* re, float* im) const noexcept
{
    // Input is already in bit-reversed order (forward()/inverse() scatter it).
    for (int len = 2; len <= m; len <<= 1)
    {
        const int half = len / 2;
        // Twiddles of this stage, contiguous: e^{-2 pi i k / len}, k < half.
        const float* wr = stageRe.data() + (half - 1);
        const float* wi = stageIm.data() + (half - 1);
        if (half < 4)
        {
            // Short groups: plain loop (no vector set-up per group).
            for (int start = 0; start < m; start += len)
                for (int k = 0; k < half; ++k)
                {
                    const int a = start + k, b = a + half;
                    const float xr = re[b] * wr[k] - im[b] * wi[k];
                    const float xi = re[b] * wi[k] + im[b] * wr[k];
                    re[b] = re[a] - xr;
                    im[b] = im[a] - xi;
                    re[a] += xr;
                    im[a] += xi;
                }
        }
        else
        {
            for (int start = 0; start < m; start += len)
                butterflyRun (re + start, im + start, re + start + half, im + start + half, wr, wi, half);
        }
    }
}

void Fft::forward (const float* in, float* outRe, float* outIm) noexcept
{
    // Pack even/odd samples as one complex sequence of half length.
    // Written straight to their bit-reversed positions.
    for (int k = 0; k < m; ++k)
    {
        const auto j = idx (bitRev[idx (k)]);
        workRe[j] = in[2 * k];
        workIm[j] = in[2 * k + 1];
    }

    butterflies (workRe.data(), workIm.data());

    // Split: X[k] = E[k] + W^k O[k], with
    // E = (Z[k] + conj Z[m-k]) / 2, O = (Z[k] - conj Z[m-k]) / 2i.
    for (int k = 0; k <= m; ++k)
    {
        const int a = k == m ? 0 : k;
        const int b = k == 0 ? 0 : m - k;
        const float zr = workRe[idx (a)], zi = workIm[idx (a)];
        const float cr = workRe[idx (b)], ci = -workIm[idx (b)];

        const float er = 0.5f * (zr + cr);
        const float ei = 0.5f * (zi + ci);
        // (d) / 2i where d = z - c  ->  (di / 2, -dr / 2)
        const float or_ = 0.5f * (zi - ci);
        const float oi = -0.5f * (zr - cr);

        const float wr = splitRe[idx (k)], wi = splitIm[idx (k)];
        outRe[k] = er + (or_ * wr - oi * wi);
        outIm[k] = ei + (or_ * wi + oi * wr);
    }
}

void Fft::inverse (const float* inRe, const float* inIm, float* out) noexcept
{
    // E[k] = (X[k] + conj X[m-k]) / 2, O[k] = (X[k] - conj X[m-k]) / 2 * W^-k,
    // Z[k] = E[k] + i O[k]. DC/Nyquist imaginary parts are treated as zero.
    for (int k = 0; k < m; ++k)
    {
        const float xr = inRe[k], xi = k == 0 ? 0.0f : inIm[k];
        const float cr = inRe[m - k], ci = k == 0 ? 0.0f : -inIm[m - k];

        const float er = 0.5f * (xr + cr);
        const float ei = 0.5f * (xi + ci);
        const float dr = 0.5f * (xr - cr);
        const float di = 0.5f * (xi - ci);

        // multiply by conj (W^k)
        const float wr = splitRe[idx (k)], wi = -splitIm[idx (k)];
        const float or_ = dr * wr - di * wi;
        const float oi = dr * wi + di * wr;

        // Z = E + i O; store conjugated (so a forward transform computes the
        // inverse) at the bit-reversed position.
        const auto j = idx (bitRev[idx (k)]);
        workRe[j] = er - oi;
        workIm[j] = -(ei + or_);
    }

    butterflies (workRe.data(), workIm.data());

    const float scale = 1.0f / static_cast<float> (m);
    for (int k = 0; k < m; ++k)
    {
        out[2 * k]     = workRe[idx (k)] * scale;
        out[2 * k + 1] = -workIm[idx (k)] * scale;
    }
}

void Fft::magnitudes (const float* in, float* outMag) noexcept
{
    forward (in, magRe.data(), magIm.data());
    for (int k = 0; k <= m; ++k)
        outMag[k] = std::sqrt (magRe[idx (k)] * magRe[idx (k)] + magIm[idx (k)] * magIm[idx (k)]);
}

} // namespace m2m
