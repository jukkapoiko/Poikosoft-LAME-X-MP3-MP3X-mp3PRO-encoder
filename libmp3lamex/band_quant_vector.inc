/* Spectral-band candidate kernels. All nearest-level decisions retain the
 * scalar double comparison and Float32 midpoint rounding. Independent
 * accumulation lanes permit exact square-root vectorization, and short
 * reductions are rounded in double precision. AVX2 uses FMA only for
 * nonnegative distortion/energy accumulation, never for level decisions. */
#if Q64_TIER == 1
#define BQ_N 2
#define BQ_V __m128d
#define BQ_SET _mm_set1_pd
#define BQ_ZERO _mm_setzero_pd
#define BQ_LOAD _mm_loadu_pd
#define BQ_STORE _mm_storeu_pd
#define BQ_ADD _mm_add_pd
#define BQ_MUL _mm_mul_pd
#define BQ_SUB _mm_sub_pd
#define BQ_MAX _mm_max_pd
#define BQ_SQRT _mm_sqrt_pd
#define BQ_ABS(v) _mm_andnot_pd(_mm_set1_pd(-0.0), (v))
#define BQ_ACC(v,s) _mm_add_pd((s), _mm_mul_pd((v), (v)))
#else
#define BQ_N 4
#define BQ_V __m256d
#define BQ_SET _mm256_set1_pd
#define BQ_ZERO _mm256_setzero_pd
#define BQ_LOAD _mm256_loadu_pd
#define BQ_STORE _mm256_storeu_pd
#define BQ_ADD _mm256_add_pd
#define BQ_MUL _mm256_mul_pd
#define BQ_SUB _mm256_sub_pd
#define BQ_MAX _mm256_max_pd
#define BQ_SQRT _mm256_sqrt_pd
#define BQ_ABS(v) _mm256_andnot_pd(_mm256_set1_pd(-0.0), (v))
#if Q64_TIER == 3
#define BQ_ACC(v,s) _mm256_fmadd_pd((v), (v), (s))
#else
#define BQ_ACC(v,s) _mm256_add_pd((s), _mm256_mul_pd((v), (v)))
#endif
#endif

Q64_INLINE BQ_V
Q64_NAME(band_abs)(LAME_FLOAT const *x)
{
#if LAME_USE_FLOAT32
#if Q64_TIER == 1
    return BQ_ABS(_mm_cvtps_pd(_mm_castsi128_ps(_mm_loadl_epi64((__m128i const *)(void const *)x))));
#else
    return BQ_ABS(_mm256_cvtps_pd(_mm_loadu_ps(x)));
#endif
#else
    return BQ_ABS(BQ_LOAD(x));
#endif
}

Q64_INLINE double
Q64_NAME(band_sum)(BQ_V x)
{
    double a[BQ_N];
    BQ_STORE(a, x);
#if BQ_N == 2
    return a[0] + a[1];
#else
    return (a[0] + a[1]) + (a[2] + a[3]);
#endif
}

Q64_INLINE double
Q64_NAME(band_max)(BQ_V x)
{
    double a[BQ_N];
    BQ_STORE(a, x);
#if BQ_N == 2
    return Max(a[0], a[1]);
#else
    return Max(Max(a[0], a[1]), Max(a[2], a[3]));
#endif
}

Q64_ATTR void
Q64_NAME(band_stats)(int n, LAME_FLOAT const *xr, double *energy,
                     double *peak, double *mass)
{
    BQ_V e = BQ_ZERO(), p = BQ_ZERO(), m = BQ_ZERO();
    int j = 0;
    for (; j + BQ_N <= n; j += BQ_N) {
        BQ_V x = Q64_NAME(band_abs)(xr + j);
        e = BQ_ACC(x, e);
        p = BQ_MAX(p, BQ_MUL(x, x));
        m = BQ_ADD(m, x);
    }
    *energy = Q64_NAME(band_sum)(e);
    *peak = Q64_NAME(band_max)(p);
    *mass = Q64_NAME(band_sum)(m);
    for (; j < n; ++j) {
        double const x = fabs((double)xr[j]), v = x * x;
        *energy += v;
        *peak = Max(*peak, v);
        *mass += x;
    }
}

Q64_ATTR void
Q64_NAME(band_power)(int n, LAME_FLOAT const *xr, double *x34)
{
    int j = 0;
    for (; j + BQ_N <= n; j += BQ_N) {
        BQ_V x = Q64_NAME(band_abs)(xr + j);
        BQ_STORE(x34 + j, BQ_SQRT(BQ_MUL(x, BQ_SQRT(x))));
    }
    for (; j < n; ++j) {
        double const x = fabs((double)xr[j]);
        x34[j] = sqrt(x * sqrt(x));
    }
}

/* Load levels already validated by the surrounding kernel. */
Q64_INLINE BQ_V
Q64_NAME(band_levels)(LAME_FLOAT const *pow43, __m128i k)
{
#if Q64_TIER == 1
    int const k0 = _mm_cvtsi128_si32(k);
    int const k1 = _mm_cvtsi128_si32(_mm_srli_si128(k, 4));
    return _mm_set_pd(pow43[k1], pow43[k0]);
#elif Q64_TIER == 2
    int i[4];
    _mm_storeu_si128((__m128i *)(void *)i, k);
    return _mm256_setr_pd(pow43[i[0]], pow43[i[1]], pow43[i[2]], pow43[i[3]]);
#else
#if LAME_USE_FLOAT32
    /* Small levels typical of high-frequency tails fit in one table register. */
    if (_mm_testz_si128(k, _mm_set1_epi32(~7))) {
        __m256 v = _mm256_permutevar8x32_ps(_mm256_loadu_ps(pow43),
                     _mm256_castsi128_si256(k));
        return _mm256_cvtps_pd(_mm256_castps256_ps128(v));
    }
    return _mm256_cvtps_pd(_mm_i32gather_ps(pow43, k, 4));
#else
    return _mm256_i32gather_pd(pow43, k, 8);
#endif
#endif
}

/* Compute the base/sparse candidate loss without requantizing coefficients. */
Q64_ATTR int
Q64_NAME(band_distortion)(int n, LAME_FLOAT const *xr, int const *q, double step,
                          LAME_FLOAT const *pow43, double *err, double *rec)
{
    BQ_V a = BQ_ZERO(), b = BQ_ZERO(), st = BQ_SET(step);
    int j = 0;
    for (; j + BQ_N <= n; j += BQ_N) {
#if BQ_N == 2
        __m128i k = _mm_loadl_epi64((__m128i const *)(void const *)(q + j));
#else
        __m128i k = _mm_loadu_si128((__m128i const *)(void const *)(q + j));
#endif
        __m128i bad = _mm_or_si128(_mm_cmpgt_epi32(k, _mm_set1_epi32(IXMAX_VAL)),
                                   _mm_cmpgt_epi32(_mm_setzero_si128(), k));
#if BQ_N == 2
        if (_mm_movemask_epi8(bad) & 255)
#else
        if (_mm_movemask_epi8(bad))
#endif
            return 0;
        BQ_V y = BQ_MUL(st, Q64_NAME(band_levels)(pow43, k));
        BQ_V e = BQ_SUB(Q64_NAME(band_abs)(xr + j), y);
        a = BQ_ACC(e, a);
        b = BQ_ACC(y, b);
    }
    *err = Q64_NAME(band_sum)(a);
    *rec = Q64_NAME(band_sum)(b);
    for (; j < n; ++j) {
        int const k = q[j];
        if (k < 0 || k > IXMAX_VAL)
            return 0;
        double const y = step * pow43[k], e = fabs((double)xr[j]) - y;
        *err += e * e;
        *rec += y * y;
    }
    return 1;
}

Q64_ATTR int
Q64_NAME(band)(int n, LAME_FLOAT const *xr, double const *x34, double factor,
               double step, LAME_FLOAT const *pow43, int *q, double *err, double *rec)
{
    BQ_V a = BQ_ZERO(), b = BQ_ZERO();
    BQ_V fac = BQ_SET(factor), st = BQ_SET(step), hs = BQ_SET(0.5 * step);
    BQ_V zero = BQ_ZERO(), limit = BQ_SET(IXMAX_VAL + 1.0);
    int j = 0;
    for (; j + BQ_N <= n; j += BQ_N) {
        BQ_V p = BQ_MUL(BQ_LOAD(x34 + j), fac);
        __m128i k;
        BQ_V x = Q64_NAME(band_abs)(xr + j), z0, z1, sum, m, y, e;
#if Q64_TIER == 1
        if (_mm_movemask_pd(_mm_and_pd(_mm_cmpge_pd(p, zero),
                                       _mm_cmplt_pd(p, limit))) != 3)
            return 0;
        k = _mm_cvttpd_epi32(p);
        {
            int const k0 = _mm_cvtsi128_si32(k);
            int const k1 = _mm_cvtsi128_si32(_mm_srli_si128(k, 4));
            LAME_FLOAT v00 = pow43[k0], v01 = pow43[k0 + 1];
            LAME_FLOAT v10 = pow43[k1], v11 = pow43[k1 + 1];
            z0 = _mm_set_pd(v10, v00);
            z1 = _mm_set_pd(v11, v01);
            sum = _mm_set_pd(v10 + v11, v00 + v01);
        }
        m = _mm_cmpgt_pd(x, _mm_mul_pd(hs, sum));
        k = _mm_sub_epi32(k, _mm_shuffle_epi32(_mm_castpd_si128(m), _MM_SHUFFLE(2, 0, 2, 0)));
        if (_mm_movemask_epi8(_mm_cmpgt_epi32(k, _mm_set1_epi32(IXMAX_VAL))) & 255)
            return 0;
        _mm_storel_epi64((__m128i *)(void *)(q + j), k);
        y = BQ_MUL(st, _mm_or_pd(_mm_and_pd(m, z1), _mm_andnot_pd(m, z0)));
#else
        if (_mm256_movemask_pd(_mm256_and_pd(_mm256_cmp_pd(p, zero, _CMP_GE_OQ),
                                            _mm256_cmp_pd(p, limit, _CMP_LT_OQ))) != 15)
            return 0;
        k = _mm256_cvttpd_epi32(p);
#if Q64_TIER == 3
        {
            __m128i kp = _mm_add_epi32(k, _mm_set1_epi32(1));
#if LAME_USE_FLOAT32
            __m256i idx = _mm256_inserti128_si256(_mm256_castsi128_si256(k), kp, 1);
            __m256 v;
            if (_mm256_testz_si256(idx, _mm256_set1_epi32(~7)))
                v = _mm256_permutevar8x32_ps(_mm256_loadu_ps(pow43), idx);
            else
                v = _mm256_i32gather_ps(pow43, idx, 4);
            __m128 v0 = _mm256_castps256_ps128(v), v1 = _mm256_extractf128_ps(v, 1);
            z0 = _mm256_cvtps_pd(v0);
            z1 = _mm256_cvtps_pd(v1);
            sum = _mm256_cvtps_pd(_mm_add_ps(v0, v1));
#else
            z0 = _mm256_i32gather_pd(pow43, k, 8);
            z1 = _mm256_i32gather_pd(pow43, kp, 8);
            sum = _mm256_add_pd(z0, z1);
#endif
        }
#else
        {
            int idx[4];
            _mm_storeu_si128((__m128i *)(void *)idx, k);
#if LAME_USE_FLOAT32
            __m128 v0 = _mm_setr_ps(pow43[idx[0]], pow43[idx[1]], pow43[idx[2]], pow43[idx[3]]);
            __m128 v1 = _mm_setr_ps(pow43[idx[0] + 1], pow43[idx[1] + 1],
                                    pow43[idx[2] + 1], pow43[idx[3] + 1]);
            z0 = _mm256_cvtps_pd(v0);
            z1 = _mm256_cvtps_pd(v1);
            sum = _mm256_cvtps_pd(_mm_add_ps(v0, v1));
#else
            z0 = _mm256_setr_pd(pow43[idx[0]], pow43[idx[1]], pow43[idx[2]], pow43[idx[3]]);
            z1 = _mm256_setr_pd(pow43[idx[0] + 1], pow43[idx[1] + 1],
                                 pow43[idx[2] + 1], pow43[idx[3] + 1]);
            sum = _mm256_add_pd(z0, z1);
#endif
        }
#endif
        m = _mm256_cmp_pd(x, _mm256_mul_pd(hs, sum), _CMP_GT_OQ);
#if Q64_TIER == 3
        __m128i inc = _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(
             _mm256_castpd_si256(m), _mm256_setr_epi32(0, 2, 4, 6, 0, 0, 0, 0)));
#else
        __m128i lo = _mm_castpd_si128(_mm256_castpd256_pd128(m));
        __m128i hi = _mm_castpd_si128(_mm256_extractf128_pd(m, 1));
        __m128i inc = _mm_unpacklo_epi64(_mm_shuffle_epi32(lo, _MM_SHUFFLE(2, 0, 2, 0)),
                                         _mm_shuffle_epi32(hi, _MM_SHUFFLE(2, 0, 2, 0)));
#endif
        k = _mm_sub_epi32(k, inc);
        if (_mm_movemask_epi8(_mm_cmpgt_epi32(k, _mm_set1_epi32(IXMAX_VAL))))
            return 0;
        _mm_storeu_si128((__m128i *)(void *)(q + j), k);
        y = BQ_MUL(st, _mm256_blendv_pd(z0, z1, m));
#endif
        e = BQ_SUB(x, y);
        a = BQ_ACC(e, a);
        b = BQ_ACC(y, b);
    }
    *err = Q64_NAME(band_sum)(a);
    *rec = Q64_NAME(band_sum)(b);
    for (; j < n; ++j) {
        double const x = fabs((double)xr[j]), p = x34[j] * factor;
        if (!(p >= 0.0 && p < IXMAX_VAL + 1.0))
            return 0;
        int k = (int)p;
        if (x > 0.5 * step * (pow43[k] + pow43[k + 1]))
            ++k;
        if (k > IXMAX_VAL)
            return 0;
        q[j] = k;
        double const y = step * pow43[k], e = x - y;
        *err += e * e;
        *rec += y * y;
    }
    return 1;
}

#undef BQ_N
#undef BQ_V
#undef BQ_SET
#undef BQ_ZERO
#undef BQ_LOAD
#undef BQ_STORE
#undef BQ_ADD
#undef BQ_MUL
#undef BQ_SUB
#undef BQ_MAX
#undef BQ_SQRT
#undef BQ_ABS
#undef BQ_ACC
