/* Internal per-instance SIMD dispatch. Include after vector_impl_t. */
#ifndef LAME_SIMD_DISPATCH_H
#define LAME_SIMD_DISPATCH_H

typedef struct {
	vector_impl_t fft;
	vector_impl_t spectral_power;
	vector_impl_t huffman;
	vector_impl_t mid_side;
	vector_impl_t polyphase;
	vector_impl_t alias_reduction;
	vector_impl_t transient_fir;
	int packed_polyphase;
	lame_src_dot_t src_dot;
#if LAME_ENABLE_MP3PRO
	pro_halfband8_t pro_halfband8;
#endif
	void (*window_head)(const LAME_FLOAT *, const LAME_FLOAT *, LAME_FLOAT *);
	void (*alias)(LAME_FLOAT *, const LAME_FLOAT *, const LAME_FLOAT *);
	void (*midside)(LAME_FLOAT *, LAME_FLOAT *, unsigned int);
	void (*psy_peaks)(const LAME_FLOAT *, LAME_FLOAT *);
#if LAME_ENABLE_MP3X
    double (*mp3x_mismatch)(const double *, const double *, const double *, int, double, double);
    int mp3x_mismatch_min;
#endif
} simd_dispatch_t;

typedef struct {
    void (*band_stats)(int, const LAME_FLOAT *, double *, double *, double *);
    void (*band_power)(int, const LAME_FLOAT *, double *);
    int (*band_distortion)(int, const LAME_FLOAT *, const int *, double,
                          const LAME_FLOAT *, double *, double *);
    unsigned int band_min;
    int (*band_quantize)(int, const LAME_FLOAT *, const double *, double, double,
                        const LAME_FLOAT *, int *, double *, double *);
	void (*quantize)(unsigned int, LAME_FLOAT, const LAME_FLOAT *, int *, const LAME_FLOAT *);
	LAME_FLOAT (*noise)(const LAME_FLOAT *, const LAME_FLOAT *, unsigned int, LAME_FLOAT, LAME_FLOAT, const LAME_FLOAT *, const LAME_FLOAT *, LAME_FLOAT);
	LAME_FLOAT (*recon_noise)(const LAME_FLOAT *, const int *, unsigned int, LAME_FLOAT, const LAME_FLOAT *);
    unsigned int recon_noise_min;
    unsigned int quantize_min;
	unsigned int noise_min;
	int initialized;
} simd_quantizer_dispatch_t;

struct lame_internal_flags;
void simd_dispatch_init(struct lame_internal_flags *gfc, int mp3pro);
#endif
