/* MP3X uses binary64 analysis in both native encoder precisions.
 * SSE2 and AVX compute independent residuals; sums retain scalar order.
 * AVX2 shares the AVX routine (no fused operations or gathers required).
 */
#if LAME_ENABLE_MP3X && Q64_TIER != 3
/** \internal Weighted spectral mismatch over a contiguous source run.
 *  \param src Source magnitudes. \param dst Target magnitudes.
 *  \param denom Positive frequency weights. \param n Number of lines.
 *  \param scale Source gain. \param sum Previous ordered sum.
 *  \return Updated sum, with each division and addition in scalar order.
 */
Q64_ATTR double
Q64_NAME(mp3x_mismatch)(const double *src, const double *dst,
                        const double *denom, int n, double scale, double sum)
{
    int i = 0;
#if Q64_TIER == 1
    __m128d gain = _mm_set1_pd(scale);
    for (; i + 2 <= n; i += 2) {
        double lane[2];
        __m128d d = _mm_sub_pd(_mm_loadu_pd(dst + i),
                               _mm_mul_pd(_mm_loadu_pd(src + i), gain));
        _mm_storeu_pd(lane, _mm_div_pd(_mm_mul_pd(d, d), _mm_loadu_pd(denom + i)));
        sum += lane[0];
        sum += lane[1];
    }
#else
    __m256d gain = _mm256_set1_pd(scale);
    for (; i + 4 <= n; i += 4) {
        double lane[4];
        __m256d d = _mm256_sub_pd(_mm256_loadu_pd(dst + i),
                                  _mm256_mul_pd(_mm256_loadu_pd(src + i), gain));
        _mm256_storeu_pd(lane, _mm256_div_pd(_mm256_mul_pd(d, d),
                                            _mm256_loadu_pd(denom + i)));
        sum += lane[0];
        sum += lane[1];
        sum += lane[2];
        sum += lane[3];
    }
#endif
    for (; i < n; ++i) {
        double d = dst[i] - src[i] * scale;
        sum += d * d / denom[i];
    }
    return sum;
}
#endif
