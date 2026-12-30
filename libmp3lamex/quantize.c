/*
 * MP3 quantization
 *
 *      Copyright (c) 1999-2000 Mark Taylor
 *      Copyright (c) 1999-2003 Takehiro Tominaga
 *      Copyright (c) 2000-2019 Robert Hegemann
 *      Copyright (c) 2001-2005 Gabriel Bouvigne
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.     See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 */
 
 /*
 LAME-X | LAME extended MP3 encoder 
 Modified by Jukka Poikolainen / Poikosoft / https://www.poikosoft.com
 Modifications Copyright(c) Jukka Poikolainen & Poikosoft
*/

/* $Id$ */

#ifdef HAVE_CONFIG_H
# include <config.h>
#endif

#include <stddef.h>

#include "lame.h"
#include "machine.h"
#include "encoder.h"
#include "util.h"
#include "quantize_pvt.h"
#include "float64_quantize.h"
#include "reservoir.h"
#include "bitstream.h"
#include "vbrquantize.h"
#include "quantize.h"
#include "tables.h"
#if LAME_ENABLE_MP3X
#include "lame-analysis.h"
#endif


/* convert from L/R <-> Mid/Side */
static void
ms_convert(lame_internal_flags *gfc, int gr)
{
    III_side_info_t *l3_side = &gfc->l3_side;
#if defined(LAME_F64_X86)
    LAME_FLOAT *l = l3_side->tt[gr][0].granule.xr;
    LAME_FLOAT *r = l3_side->tt[gr][1].granule.xr;
    if(gfc->simd.midside) {
        gfc->simd.midside(l, r, SAMPLES_PER_GRANULE);
        return;
    }
#endif
    int     i;
    for (i = 0; i < SAMPLES_PER_GRANULE; ++i) {
        LAME_FLOAT   l, r;
        l = l3_side->tt[gr][0].granule.xr[i];
        r = l3_side->tt[gr][1].granule.xr[i];
        l3_side->tt[gr][0].granule.xr[i] = (l + r) * (LAME_FLOAT) (SQRT2 * 0.5);
        l3_side->tt[gr][1].granule.xr[i] = (l - r) * (LAME_FLOAT) (SQRT2 * 0.5);
    }
}

/************************************************************************
 *
 *      init_outer_loop()
 *  mt 6/99
 *
 *  initializes cod_info, scalefac and xrpow
 *
 *  returns 0 if all energies in xr are zero, else 1
 *
 ************************************************************************/

static void
init_xrpow_core_c(gr_info * const cod_info, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE], int upper, LAME_FLOAT * sum)
{
    int     i;
    LAME_FLOAT   tmp;
    *sum = 0;
    for (i = 0; i <= upper; ++i) {
        tmp = fabs(cod_info->granule.xr[i]);
        *sum += tmp;
        xrpow[i] = sqrt(tmp * sqrt(tmp));

        if (xrpow[i] > cod_info->quant.xrpow_max)
            cod_info->quant.xrpow_max = xrpow[i];
    }
}


void
init_xrpow_core_init(lame_internal_flags * const gfc)
{
    if(!gfc->init_xrpow_core)
        gfc->init_xrpow_core = init_xrpow_core_c;

}


static int
init_xrpow(lame_internal_flags * gfc, gr_info * const cod_info, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    LAME_FLOAT   sum = 0;
    int     i;
    int const upper = cod_info->granule.max_nonzero_coeff;

    assert(xrpow != NULL);
    cod_info->quant.xrpow_max = 0;

    /*  check if there is some energy we have to quantize
     *  and calculate xrpow matching our fresh scalefactors
     */
    assert(0 <= upper && upper <= 575);
    memset(&(xrpow[upper]), 0, (SAMPLES_PER_GRANULE - upper) * sizeof(xrpow[0]));


    gfc->init_xrpow_core(cod_info, xrpow, upper, &sum);

    /*  return 1 if we have something to quantize, else 0
     */
    if (sum > (LAME_FLOAT) 1E-20) {
        int     j = 0;
        if (gfc->sv_qnt.substep_shaping & SUBSTEP_HALF_STEP)
            j = 1;

        for (i = 0; i < cod_info->granule.psymax; i++)
            gfc->sv_qnt.pseudohalf[i] = j;

        return 1;
    }

    memset(cod_info->quant.l3_enc, 0, sizeof(cod_info->quant.l3_enc));
    return 0;
}


static void
init_outer_loop(lame_internal_flags const *gfc, gr_info * const cod_info)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int     sfb, j;
    /*  initialize fresh cod_info
     */
    cod_info->huffman.part2_3_length = 0;
    cod_info->huffman.big_values = 0;
    cod_info->huffman.count1 = 0;
    cod_info->quant.global_gain = GLOBAL_GAIN_UNITY;
    cod_info->quant.scalefac_compress = 0;
    /* mixed_block_flag, block_type was set in psymodel.c */
    cod_info->huffman.table_select[0] = 0;
    cod_info->huffman.table_select[1] = 0;
    cod_info->huffman.table_select[2] = 0;
    cod_info->quant.subblock_gain[0] = 0;
    cod_info->quant.subblock_gain[1] = 0;
    cod_info->quant.subblock_gain[2] = 0;
    cod_info->quant.subblock_gain[3] = 0; /* this one is always 0 */
    cod_info->huffman.region0_count = 0;
    cod_info->huffman.region1_count = 0;
    cod_info->quant.preflag = 0;
    cod_info->quant.scalefac_scale = 0;
    cod_info->huffman.count1table_select = 0;
    cod_info->quant.part2_length = 0;
    if (cfg->samplerate_out <= 8000) {
      cod_info->granule.sfb_lmax = SBPSY_l_8KHZ;
      cod_info->granule.sfb_smin = SBPSY_s_8KHZ;
      cod_info->granule.psy_lmax = SBPSY_l_8KHZ;
    }
    else {
      cod_info->granule.sfb_lmax = SBPSY_l;
      cod_info->granule.sfb_smin = SBPSY_s;
      cod_info->granule.psy_lmax = gfc->sv_qnt.sfb21_extra ? SBMAX_l : SBPSY_l;
    }
    cod_info->granule.psymax = cod_info->granule.psy_lmax;
    cod_info->granule.sfbmax = cod_info->granule.sfb_lmax;
    cod_info->granule.sfbdivide = 11;
    for (sfb = 0; sfb < SBMAX_l; sfb++) {
        cod_info->granule.width[sfb]
            = gfc->scalefac_band.l[sfb + 1] - gfc->scalefac_band.l[sfb];
        cod_info->granule.window[sfb] = 3; /* which is always 0. */
    }
    if (cod_info->granule.block_type == SHORT_TYPE) {
        LAME_FLOAT   ixwork[SAMPLES_PER_GRANULE];
        LAME_FLOAT  *ix;

        cod_info->granule.sfb_smin = 0;
        cod_info->granule.sfb_lmax = 0;
        if (cod_info->granule.mixed_block_flag) {
            /*
             *  MPEG-1:      sfbs 0-7 long block, 3-12 short blocks
             *  MPEG-2(.5):  sfbs 0-5 long block, 3-12 short blocks
             */
            cod_info->granule.sfb_smin = 3;
            cod_info->granule.sfb_lmax = cfg->mode_gr * 2 + 4;
        }
        if (cfg->samplerate_out <= 8000) {
            cod_info->granule.psymax
                = cod_info->granule.sfb_lmax
                + 3 * (SBPSY_s_8KHZ - cod_info->granule.sfb_smin);
            cod_info->granule.sfbmax
                = cod_info->granule.sfb_lmax + 3 * (SBPSY_s_8KHZ - cod_info->granule.sfb_smin);
        }
        else {
            cod_info->granule.psymax
                = cod_info->granule.sfb_lmax
                + 3 * ((gfc->sv_qnt.sfb21_extra ? SBMAX_s : SBPSY_s) - cod_info->granule.sfb_smin);
            cod_info->granule.sfbmax
                = cod_info->granule.sfb_lmax + 3 * (SBPSY_s - cod_info->granule.sfb_smin);
        }
        cod_info->granule.sfbdivide = cod_info->granule.sfbmax - 18;
        cod_info->granule.psy_lmax = cod_info->granule.sfb_lmax;
        /* re-order the short blocks, for more efficient encoding below */
        /* By Takehiro TOMINAGA */
        /*
           Within each scalefactor band, data is given for successive
           time windows, beginning with window 0 and ending with window 2.
           Within each window, the quantized values are then arranged in
           order of increasing frequency...
         */
        ix = &cod_info->granule.xr[gfc->scalefac_band.l[cod_info->granule.sfb_lmax]];
        memcpy(ixwork, cod_info->granule.xr, sizeof(ixwork));
        for (sfb = cod_info->granule.sfb_smin; sfb < SBMAX_s; sfb++) {
            int const start = gfc->scalefac_band.s[sfb];
            int const end = gfc->scalefac_band.s[sfb + 1];
            int     window, l;
            for (window = 0; window < 3; window++) {
                for (l = start; l < end; l++) {
                    *ix++ = ixwork[3 * l + window];
                }
            }
        }

        j = cod_info->granule.sfb_lmax;
        for (sfb = cod_info->granule.sfb_smin; sfb < SBMAX_s; sfb++) {
            cod_info->granule.width[j] = cod_info->granule.width[j + 1]
                = cod_info->granule.width[j + 2]
                = gfc->scalefac_band.s[sfb + 1] - gfc->scalefac_band.s[sfb];
            cod_info->granule.window[j] = 0;
            cod_info->granule.window[j + 1] = 1;
            cod_info->granule.window[j + 2] = 2;
            j += 3;
        }
    }

    cod_info->huffman.count1bits = 0;
    cod_info->quant.sfb_partition_table = nr_of_sfb_block[0][0];
    cod_info->quant.slen[0] = 0;
    cod_info->quant.slen[1] = 0;
    cod_info->quant.slen[2] = 0;
    cod_info->quant.slen[3] = 0;

    cod_info->granule.max_nonzero_coeff = 575;

    /*  fresh scalefactors are all zero
     */
    memset(cod_info->quant.scalefac, 0, sizeof(cod_info->quant.scalefac));

}


/************************************************************************
 *
 *      bin_search_StepSize()
 *
 *  author/date??
 *
 *  binary step size search
 *  used by outer_loop to get a quantizer step size to start with
 *
 ************************************************************************/

typedef enum {
    BINSEARCH_NONE,
    BINSEARCH_UP,
    BINSEARCH_DOWN
} binsearchDirection_t;

static int
bin_search_StepSize(lame_internal_flags * const gfc, gr_info * const cod_info,
                    int desired_rate, const int ch, const LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    int     nBits = LARGE_BITS;
    int     last_gain = -1;
    int     CurrentStep = gfc->sv_qnt.CurrentStep[ch];
    int     flag_GoneOver = 0;
    int const start = gfc->sv_qnt.OldValue[ch];
    binsearchDirection_t Direction = BINSEARCH_NONE;
    cod_info->quant.global_gain = start;
    desired_rate -= cod_info->quant.part2_length;

    assert(CurrentStep);
    for (;;) {
        int     step;
        /* At the gain endpoints the search can revisit the same trial.
         * No noise cache is used here, so reuse the immediately prior result. */
        if (last_gain != cod_info->quant.global_gain) {
            nBits = count_bits(gfc, xrpow, cod_info, 0);
            last_gain = cod_info->quant.global_gain;
        }

        if (CurrentStep == 1 || nBits == desired_rate)
            break;      /* nothing to adjust anymore */

        if (nBits > desired_rate) {
            /* increase Quantize_StepSize */
            if (Direction == BINSEARCH_DOWN)
                flag_GoneOver = 1;

            if (flag_GoneOver)
                CurrentStep /= 2;
            Direction = BINSEARCH_UP;
            step = CurrentStep;
        }
        else {
            /* decrease Quantize_StepSize */
            if (Direction == BINSEARCH_UP)
                flag_GoneOver = 1;

            if (flag_GoneOver)
                CurrentStep /= 2;
            Direction = BINSEARCH_DOWN;
            step = -CurrentStep;
        }
        cod_info->quant.global_gain += step;
        if (cod_info->quant.global_gain < 0) {
            cod_info->quant.global_gain = 0;
            flag_GoneOver = 1;
        }
        if (cod_info->quant.global_gain > GLOBAL_GAIN_MAX) {
            cod_info->quant.global_gain = GLOBAL_GAIN_MAX;
            flag_GoneOver = 1;
        }
    }

    assert(cod_info->quant.global_gain >= 0);
    assert(cod_info->quant.global_gain <= GLOBAL_GAIN_MAX);

    while (nBits > desired_rate && cod_info->quant.global_gain < GLOBAL_GAIN_MAX) {
        cod_info->quant.global_gain++;
        nBits = count_bits(gfc, xrpow, cod_info, 0);
    }
    gfc->sv_qnt.CurrentStep[ch] = (start - cod_info->quant.global_gain >= 4) ? 4 : 2;
    gfc->sv_qnt.OldValue[ch] = cod_info->quant.global_gain;
    cod_info->huffman.part2_3_length = nBits;
    return nBits;
}


/************************************************************************
 *
 *      trancate_smallspectrums()
 *
 *  Takehiro TOMINAGA 2002-07-21
 *
 *  trancate smaller nubmers into 0 as long as the noise threshold is allowed.
 *
 ************************************************************************/
static int
floatcompare(const void *v1, const void *v2)
{
    const LAME_FLOAT *const a = v1, *const b = v2;
    if (*a > *b)
        return 1;
    if (*a < *b)
        return -1;
    return 0;
}

static void
trancate_smallspectrums(lame_internal_flags const *gfc,
                        gr_info * const gi, const LAME_FLOAT * const l3_xmin, LAME_FLOAT * const work)
{
    int     sfb, j, width;
    LAME_FLOAT   distort[SFBMAX];
    calc_noise_result dummy;

    if ((!(gfc->sv_qnt.substep_shaping & SUBSTEP_SHORT_BLOCKS)
         && gi->granule.block_type == SHORT_TYPE)
        || gfc->sv_qnt.substep_shaping & SUBSTEP_RESV_FULL)
        return;
    (void) calc_noise(gfc, gi, l3_xmin, distort, &dummy, 0);
    for (j = 0; j < SAMPLES_PER_GRANULE; j++) {
        LAME_FLOAT   xr = 0.0;
        if (gi->quant.l3_enc[j] != 0)
            xr = fabs(gi->granule.xr[j]);
        work[j] = xr;
    }

    j = 0;
    sfb = 8;
    if (gi->granule.block_type == SHORT_TYPE)
        sfb = 6;
    do {
        LAME_FLOAT   allowedNoise, trancateThreshold;
        int     nsame, start;

        width = gi->granule.width[sfb];
        j += width;
        if (distort[sfb] >= 1.0)
            continue;

        qsort(&work[j - width], width, sizeof(LAME_FLOAT), floatcompare);
        if (EQ(work[j - 1], 0.0))
            continue;   /* all zero sfb */

        allowedNoise = (1.0 - distort[sfb]) * l3_xmin[sfb];
        trancateThreshold = 0.0;
        start = 0;
        do {
            LAME_FLOAT   noise;
            for (nsame = 1; start + nsame < width; nsame++)
                if (NEQ(work[start + j - width], work[start + j + nsame - width]))
                    break;

            noise = work[start + j - width] * work[start + j - width] * nsame;
            if (allowedNoise < noise) {
                if (start != 0)
                    trancateThreshold = work[start + j - width - 1];
                break;
            }
            allowedNoise -= noise;
            start += nsame;
        } while (start < width);
        if (EQ(trancateThreshold, 0.0))
            continue;

        do {
            if (fabs(gi->granule.xr[j - width]) <= trancateThreshold)
                gi->quant.l3_enc[j - width] = 0;
        } while (--width > 0);
    } while (++sfb < gi->granule.psymax);

    gi->huffman.part2_3_length = noquant_count_bits(gfc, gi, 0);
}


/*************************************************************************
 *
 *      loop_break()
 *
 *  author/date??
 *
 *  Function: Returns zero if there is a scalefac which has not been
 *            amplified. Otherwise it returns one.
 *
 *************************************************************************/

inline static int
loop_break(const gr_info * const cod_info)
{
    int     sfb;

    for (sfb = 0; sfb < cod_info->granule.sfbmax; sfb++)
        if (cod_info->quant.scalefac[sfb]
            + cod_info->quant.subblock_gain[cod_info->granule.window[sfb]] == 0)
            return 0;

    return 1;
}


/*  mt 5/99:  Function: Improved calc_noise for a single channel   */

/*************************************************************************
 *
 *      quant_compare()
 *
 *  author/date??
 *
 *  several different codes to decide which quantization is better
 *
 *************************************************************************/

static double
penalties(double noise)
{
    return FAST_LOG10(0.368 + 0.632 * noise * noise * noise);
}

static double
get_klemm_noise(const LAME_FLOAT * distort, const gr_info * const gi)
{
    int     sfb;
    double  klemm_noise = 1E-37;
    for (sfb = 0; sfb < gi->granule.psymax; sfb++)
        klemm_noise += penalties(distort[sfb]);

    return Max(1e-20, klemm_noise);
}

inline static int
quant_compare(const int quant_comp,
              const calc_noise_result * const best,
              calc_noise_result * const calc, const gr_info * const gi, const LAME_FLOAT * distort)
{
    /*
       noise is given in decibels (dB) relative to masking thesholds.

       over_noise:  ??? (the previous comment is fully wrong)
       tot_noise:   ??? (the previous comment is fully wrong)
       max_noise:   max quantization noise

     */
    int     better;

    switch (quant_comp) {
    default:
    case 9:{
            if (best->over_count > 0) {
                /* there are distorted sfb */
                better = calc->over_SSD <= best->over_SSD;
                if (calc->over_SSD == best->over_SSD)
                    better = calc->bits < best->bits;
            }
            else {
                /* no distorted sfb */
                better = ((calc->max_noise < 0) &&
                          ((calc->max_noise * 10 + calc->bits) <=
                           (best->max_noise * 10 + best->bits)));
            }
            break;
        }

    case 0:
        better = calc->over_count < best->over_count
            || (calc->over_count == best->over_count && calc->over_noise < best->over_noise)
            || (calc->over_count == best->over_count &&
                EQ(calc->over_noise, best->over_noise) && calc->tot_noise < best->tot_noise);
        break;

    case 8:
        calc->max_noise = get_klemm_noise(distort, gi);
        /* fall through */
    case 1:
        better = calc->max_noise < best->max_noise;
        break;
    case 2:
        better = calc->tot_noise < best->tot_noise;
        break;
    case 3:
        better = (calc->tot_noise < best->tot_noise)
            && (calc->max_noise < best->max_noise);
        break;
    case 4:
        better = (calc->max_noise <= 0.0 && best->max_noise > 0.2)
            || (calc->max_noise <= 0.0 &&
                best->max_noise < 0.0 &&
                best->max_noise > calc->max_noise - 0.2 && calc->tot_noise < best->tot_noise)
            || (calc->max_noise <= 0.0 &&
                best->max_noise > 0.0 &&
                best->max_noise > calc->max_noise - 0.2 &&
                calc->tot_noise < best->tot_noise + best->over_noise)
            || (calc->max_noise > 0.0 &&
                best->max_noise > -0.05 &&
                best->max_noise > calc->max_noise - 0.1 &&
                calc->tot_noise + calc->over_noise < best->tot_noise + best->over_noise)
            || (calc->max_noise > 0.0 &&
                best->max_noise > -0.1 &&
                best->max_noise > calc->max_noise - 0.15 &&
                calc->tot_noise + calc->over_noise + calc->over_noise <
                best->tot_noise + best->over_noise + best->over_noise);
        break;
    case 5:
        better = calc->over_noise < best->over_noise
            || (EQ(calc->over_noise, best->over_noise) && calc->tot_noise < best->tot_noise);
        break;
    case 6:
        better = calc->over_noise < best->over_noise
            || (EQ(calc->over_noise, best->over_noise) &&
                (calc->max_noise < best->max_noise
                 || (EQ(calc->max_noise, best->max_noise) && calc->tot_noise <= best->tot_noise)
                ));
        break;
    case 7:
        better = calc->over_count < best->over_count || calc->over_noise < best->over_noise;
        break;
    }


    if (best->over_count == 0) {
        /*
           If no distorted bands, only use this quantization
           if it is better, and if it uses less bits.
           Unfortunately, part2_3_length is sometimes a poor
           estimator of the final size at low bitrates.
         */
        better = better && calc->bits < best->bits;
    }


    return better;
}


/** \internal \brief 2^(3/8): xrpow grows by this for one scalefactor step when steps are 1.5 dB. */
#define IFQSTEP34_FINE   1.29683955465100964055
/** \internal \brief 2^(3/4): the same when steps are 3 dB (scalefac_scale set). */
#define IFQSTEP34_COARSE 1.68179283050742922612

/**
 * \internal
 * \brief Amplifies the xrpow values of one band, and keeps the largest value
 *        of the granule up to date.
 * \param xr         the first xrpow value of the band.
 * \param width      the number of values in the band.
 * \param amp        the factor.
 * \param xrpow_max  the largest xrpow value of the granule.
 */
static inline void
amp_band(LAME_FLOAT * xr, int width, LAME_FLOAT amp, LAME_FLOAT * xrpow_max)
{
    int     l;

    for (l = 0; l < width; l++) {
        xr[l] *= amp;
        if (xr[l] > *xrpow_max)
            *xrpow_max = xr[l];
    }
}

/*************************************************************************
 *
 *          amp_scalefac_bands()
 *
 *  author/date??
 *
 *  Amplify the scalefactor bands that violate the masking threshold.
 *  See ISO 11172-3 Section C.1.5.4.3.5
 *
 *  distort[] = noise/masking
 *  distort[] > 1   ==> noise is not masked
 *  distort[] < 1   ==> noise is masked
 *  max_dist = maximum value of distort[]
 *
 *  CBR/ABR use the ISO masking rule only. If all noise is masked,
 *  use 95% of the maximum distortion so the search can still advance.
 *
 *************************************************************************/
static void
amp_scalefac_bands(lame_internal_flags * gfc,
                   gr_info * const cod_info, LAME_FLOAT const *distort, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    int     j, sfb;
    LAME_FLOAT   ifqstep34, trigger;

    if (cod_info->quant.scalefac_scale == 0) {
        ifqstep34 = IFQSTEP34_FINE;
    }
    else {
        ifqstep34 = IFQSTEP34_COARSE;
    }

    /* compute maximum value of distort[]  */
    trigger = 0;
    for (sfb = 0; sfb < cod_info->granule.sfbmax; sfb++) {
        if (trigger < distort[sfb])
            trigger = distort[sfb];
    }

    if (trigger > 1.0)
        trigger = 1.0;
    else
        trigger *= .95;

    j = 0;
    for (sfb = 0; sfb < cod_info->granule.sfbmax; sfb++) {
        int const width = cod_info->granule.width[sfb];
        j += width;
        if (distort[sfb] < trigger)
            continue;

        if (gfc->sv_qnt.substep_shaping & SUBSTEP_HALF_STEP) {
            gfc->sv_qnt.pseudohalf[sfb] = !gfc->sv_qnt.pseudohalf[sfb];
        }
        cod_info->quant.scalefac[sfb]++;
        amp_band(xrpow + j - width, width, ifqstep34,
                 &cod_info->quant.xrpow_max);

    }
}

/*************************************************************************
 *
 *      inc_scalefac_scale()
 *
 *  Takehiro Tominaga 2000-xx-xx
 *
 *  turns on scalefac scale and adjusts scalefactors
 *
 *************************************************************************/

static void
inc_scalefac_scale(gr_info * const cod_info, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    int     j, sfb;

    j = 0;
    for (sfb = 0; sfb < cod_info->granule.sfbmax; sfb++) {
        int const width = cod_info->granule.width[sfb];
        int     s = cod_info->quant.scalefac[sfb];
        if (cod_info->quant.preflag)
            s += pretab[sfb];
        j += width;
        if (s & 1) {
            s++;
            amp_band(xrpow + j - width, width, IFQSTEP34_FINE,
                     &cod_info->quant.xrpow_max);
        }
        cod_info->quant.scalefac[sfb] = s >> 1;
    }
    cod_info->quant.preflag = 0;
    cod_info->quant.scalefac_scale = 1;
}


/*************************************************************************
 *
 *      inc_subblock_gain()
 *
 *  Takehiro Tominaga 2000-xx-xx
 *
 *  increases the subblock gain and adjusts scalefactors
 *
 *************************************************************************/

static int
inc_subblock_gain(const lame_internal_flags * const gfc, gr_info * const cod_info, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    int     sfb, window;
    int    *const scalefac = cod_info->quant.scalefac;

    /* subbloc_gain can't do anything in the long block region */
    for (sfb = 0; sfb < cod_info->granule.sfb_lmax; sfb++) {
        if (scalefac[sfb] >= 16)
            return 1;
    }

    for (window = 0; window < 3; window++) {
        int     s1, s2, j;
        s1 = s2 = 0;

        for (sfb = cod_info->granule.sfb_lmax + window; sfb < cod_info->granule.sfbdivide;
             sfb += 3) {
            if (s1 < scalefac[sfb])
                s1 = scalefac[sfb];
        }
        for (; sfb < cod_info->granule.sfbmax; sfb += 3) {
            if (s2 < scalefac[sfb])
                s2 = scalefac[sfb];
        }

        if (s1 < 16 && s2 < 8)
            continue;

        if (cod_info->quant.subblock_gain[window] >= 7)
            return 1;

        /* even though there is no scalefactor for sfb12
         * subblock gain affects upper frequencies too, that's why
         * we have to go up to SBMAX_s
         */
        cod_info->quant.subblock_gain[window]++;
        j = gfc->scalefac_band.l[cod_info->granule.sfb_lmax];
        for (sfb = cod_info->granule.sfb_lmax + window; sfb < cod_info->granule.sfbmax; sfb += 3) {
            LAME_FLOAT   amp;
            int const width = cod_info->granule.width[sfb];
            int     s = scalefac[sfb];
            assert(s >= 0);
            s = s - (4 >> cod_info->quant.scalefac_scale);
            if (s >= 0) {
                scalefac[sfb] = s;
                j += width * 3;
                continue;
            }

            scalefac[sfb] = 0;
            {
                /* s is negative here (the s >= 0 case continued above), so the
                   original s << (scalefac_scale + 1) was a shift of a negative
                   value. The intent is s * 2^(scalefac_scale + 1); expressing it
                   as a multiply by a power of two is defined and value-identical
                   (the small negative s cannot overflow). */
                int const gain
                    = GLOBAL_GAIN_UNITY + s * (1 << (cod_info->quant.scalefac_scale + 1));
                amp = IPOW20(gfc, gain);
            }
            j += width * (window + 1);
            amp_band(xrpow + j - width, width, amp,
                     &cod_info->quant.xrpow_max);
            j += width * (3 - window - 1);
        }

        {
            LAME_FLOAT const amp = IPOW20(gfc, GLOBAL_GAIN_UNITY - 8); /* one subblock gain step */
            j += cod_info->granule.width[sfb] * (window + 1);
            amp_band(xrpow + j - cod_info->granule.width[sfb],
                     cod_info->granule.width[sfb], amp,
                     &cod_info->quant.xrpow_max);
        }
    }
    return 0;
}


/********************************************************************
 *
 *      balance_noise()
 *
 *  Takehiro Tominaga /date??
 *  Robert Hegemann 2000-09-06: made a function of it
 *
 *  amplifies scalefactor bands,
 *   - if all are already amplified returns 0
 *   - if some bands are amplified too much:
 *      * try to increase scalefac_scale
 *      * if already scalefac_scale was set
 *          try on short blocks to increase subblock gain
 *
 ********************************************************************/
inline static int
balance_noise(lame_internal_flags * gfc,
              gr_info * const cod_info, LAME_FLOAT const *distort, LAME_FLOAT xrpow[SAMPLES_PER_GRANULE])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int     status;

    amp_scalefac_bands(gfc, cod_info, distort, xrpow);

    /* check to make sure we have not amplified too much
     * loop_break returns 0 if there is an unamplified scalefac
     * scale_bitcount returns 0 if no scalefactors are too large
     */

    status = loop_break(cod_info);

    if (status)
        return 0;       /* all bands amplified */

    /* not all scalefactors have been amplified.  so these
     * scalefacs are possibly valid.  encode them:
     */
    status = scale_bitcount(gfc, cod_info);

    if (!status)
        return 1;       /* amplified some bands not exceeding limits */

    /*  some scalefactors are too large.
     *  lets try setting scalefac_scale=1
     */
    if (cfg->noise_shaping > 1) {
        memset(&gfc->sv_qnt.pseudohalf[0], 0, sizeof(gfc->sv_qnt.pseudohalf));
        if (!cod_info->quant.scalefac_scale) {
            inc_scalefac_scale(cod_info, xrpow);
            status = 0;
        }
        else {
            if (cod_info->granule.block_type == SHORT_TYPE && cfg->subblock_gain > 0) {
                status = inc_subblock_gain(gfc, cod_info, xrpow)
                    || loop_break(cod_info);
            }
        }
    }

    if (!status) {
        status = scale_bitcount(gfc, cod_info);
    }
    return !status;
}


/**
 * \internal
 * \brief Raises the global gain until the granule needs at most \a limit bits.
 *
 * Each step quantizes the granule again and stores its size in
 * part2_3_length. The gain stops one above \a maxggain at most.
 *
 * \param gfc         the encoder.
 * \param xrpow       the spectrum, raised to the power 3/4.
 * \param gi          the granule; its global gain and size change.
 * \param prev_noise  the noise cache of count_bits().
 * \param limit       the most bits the granule may need.
 * \param maxggain    the largest global gain allowed.
 * \return 1 if the granule fits at a gain of \a maxggain or less, else 0.
 */
inline static int
raise_gain_until_fits(lame_internal_flags const *gfc, LAME_FLOAT const *xrpow, gr_info * gi,
                      calc_noise_data * prev_noise, int limit, int maxggain,
                      int reuse_current, int *stable_count1)
{
    int previous_count1 = prev_noise->sfb_count1;

    /* A repeated trial at the same gain can use the existing result only
     * if the previous count did not change the count1-cache boundary. */
    if (!reuse_current)
        gi->huffman.part2_3_length = count_bits(gfc, xrpow, gi, prev_noise);
    while (gi->huffman.part2_3_length > limit && gi->quant.global_gain <= maxggain) {
        gi->quant.global_gain++;
        previous_count1 = prev_noise->sfb_count1;
        gi->huffman.part2_3_length = count_bits(gfc, xrpow, gi, prev_noise);
    }
    if (stable_count1)
        *stable_count1 = previous_count1 == prev_noise->sfb_count1;
    return gi->quant.global_gain <= maxggain;
}


/************************************************************************
 *
 *  outer_loop ()
 *
 *  Function: The outer iteration loop controls the masking conditions
 *  of all scalefactorbands. It computes the best scalefac and
 *  global gain. This module calls the inner iteration loop
 *
 *  mt 5/99 completely rewritten to allow for bit reservoir control,
 *  mid/side channels with L/R or mid/side masking thresholds,
 *  and chooses best quantization instead of last quantization when
 *  no distortion free quantization can be found.
 *
 *  added VBR support mt 5/99
 *
 *  some code shuffle rh 9/00
 ************************************************************************/


static LAME_FLOAT
outer_loop(lame_internal_flags * gfc, gr_info * const cod_info, const LAME_FLOAT * const l3_xmin, /* allowed distortion */
           LAME_FLOAT xrpow[SAMPLES_PER_GRANULE], /* coloured magnitudes of spectral */
           const int ch, const int targ_bits)
{                       /* maximum allowed bits */
    SessionConfig_t const *const cfg = &gfc->cfg;
    gr_huffman best_huffman;
    gr_quant best_quant;
    int     best_is_current;
    LAME_FLOAT   distort[SFBMAX];
    calc_noise_result best_noise_info;
    int     huff_bits;
    int     better;
    calc_noise_data prev_noise;
    int     best_part2_3_length = 9999999;


    (void) bin_search_StepSize(gfc, cod_info, targ_bits, ch, xrpow);


    memset(&prev_noise, 0, sizeof(calc_noise_data));


    /* compute the distortion in this quantization */
    /* coefficients and thresholds both l/r (or both mid/side) */
    (void) calc_noise(gfc, cod_info, l3_xmin, distort, &best_noise_info, &prev_noise);
    best_noise_info.bits = cod_info->huffman.part2_3_length;


    /* the trials change cod_info in place; the best one so far is kept as
       the two pieces a trial changes */
    best_huffman = cod_info->huffman;
    best_quant = cod_info->quant;
    best_is_current = 1;

    /* BEGIN MAIN LOOP */
    do {
        calc_noise_result noise_info;
        int     maxggain = GLOBAL_GAIN_MAX;
        int     stable_count1;

        /* Check if the last scalefactor band is distorted.
         * in VBR mode we can't get rid of the distortion, so quit now
         * and VBR mode will try again with more bits.
         * (makes a 10% speed increase, the files I tested were
         * binary identical, 2000/05/20 Robert Hegemann)
         * distort[] > 1 means noise > allowed noise
         */
        if (gfc->sv_qnt.sfb21_extra && cod_info->granule.sfbmax < cod_info->granule.psymax) {
            if (distort[cod_info->granule.sfbmax] > 1.0)
                break;
            if (cod_info->granule.block_type == SHORT_TYPE
                && cod_info->granule.sfbmax + 2 < cod_info->granule.psymax
                && (distort[cod_info->granule.sfbmax + 1] > 1.0
                    || distort[cod_info->granule.sfbmax + 2] > 1.0))
                break;
        }

        /* try a new scalefactor conbination on cod_info */
        best_is_current = 0;
        if (balance_noise(gfc, cod_info, distort, xrpow) == 0)
            break;
        if (cod_info->quant.scalefac_scale)
            maxggain = GLOBAL_GAIN_MAX - 1; /* global_gain + scalefac_scale stays <= GLOBAL_GAIN_MAX */

        /* inner_loop starts with the initial quantization step computed above
         * and slowly increases until the bits < huff_bits.
         * Thus it is important not to start with too large of an inital
         * quantization step.  Too small is ok, but inner_loop will take longer
         */
        huff_bits = targ_bits - cod_info->quant.part2_length;
        if (huff_bits <= 0)
            break;

        /*  increase quantizer stepsize until needed bits are below maximum
         */
        if (!raise_gain_until_fits(gfc, xrpow, cod_info, &prev_noise, huff_bits, maxggain,
                                   0, &stable_count1))
            break;

        if (best_noise_info.over_count == 0
			) {
            if (!raise_gain_until_fits(gfc, xrpow, cod_info, &prev_noise,
                                       best_part2_3_length, maxggain, stable_count1, 0))
                break;
        }

        /* compute the distortion in this quantization */
        (void) calc_noise(gfc, cod_info, l3_xmin, distort, &noise_info, &prev_noise);
        noise_info.bits = cod_info->huffman.part2_3_length;

        /* check if this quantization is better
         * than our saved quantization */
        if (cod_info->granule.block_type != SHORT_TYPE) /* NORM, START or STOP type */
            better = cfg->quant_comp;
        else
            better = cfg->quant_comp_short;


        {
            better = quant_compare(better, &best_noise_info, &noise_info, cod_info, distort);
            /* Prefer fewer severe mask violations among existing candidates.
             * Preserve C7's bit-budget and its fully masked comparison rule. */
            if(cfg->version == 1 && cfg->quant_comp == 6 &&
               cod_info->granule.block_type == NORM_TYPE && best_noise_info.over_count > 0 &&
               cfg->vbr == vbr_abr) {
                double score = noise_info.over_noise + 0.5 * Max(0.0, noise_info.max_noise)
                               + 0.05 * noise_info.over_count;
                double best_score = best_noise_info.over_noise + 0.5 * Max(0.0, best_noise_info.max_noise)
                                    + 0.05 * best_noise_info.over_count;
                better = score < best_score || (EQ(score, best_score) && better);
            }
        }


        /* save data so we can restore this quantization later */
        if (better) {
            best_part2_3_length = cod_info->huffman.part2_3_length;
            best_noise_info = noise_info;
            best_huffman = cod_info->huffman;
            best_quant = cod_info->quant;
            best_is_current = 1;
        }
    }
    while ((cod_info->quant.global_gain + cod_info->quant.scalefac_scale) < GLOBAL_GAIN_MAX);

    if (!best_is_current) {
        cod_info->huffman = best_huffman;
        cod_info->quant = best_quant;
    }
    assert((cod_info->quant.global_gain + cod_info->quant.scalefac_scale) <= GLOBAL_GAIN_MAX);
    /*  finish up
     */
    /*  do the 'substep shaping'
     */
    if (gfc->sv_qnt.substep_shaping & SUBSTEP_TRUNCATE)
        trancate_smallspectrums(gfc, cod_info, l3_xmin, xrpow);


    return best_noise_info.max_noise;
}


/************************************************************************
 *
 *      iteration_finish_one()
 *
 *  Robert Hegemann 2000-09-06
 *
 *  update reservoir status after FINAL quantization/bitrate
 *
 ************************************************************************/

static void
iteration_finish_one(lame_internal_flags * gfc, int gr, int ch)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    III_side_info_t *const l3_side = &gfc->l3_side;
    gr_info *const cod_info = &l3_side->tt[gr][ch];

    /*  try some better scalefac storage
     */
    best_scalefac_store(gfc, gr, ch, l3_side);

    /*  best huffman_divide may save some bits too
     */
    if (cfg->use_best_huffman == 1)
        best_huffman_divide(gfc, cod_info);

    /*  update reservoir status after FINAL quantization/bitrate
     */
    ResvAdjust(gfc, cod_info);
}


#define BAND_CANDIDATES 8

typedef struct {
    double cost;
    int bits;
    int sf;
    int valid;
} band_search_candidate;

/* The hot price loop reads compact, ordered affine rate/loss curves.
 * Rate is converted exactly from the cached integer bits only once. */
typedef struct {
    double cost[BAND_CANDIDATES];
    double rate[BAND_CANDIDATES];
    int index[BAND_CANDIDATES];
    int count;
} band_price_curve;

typedef struct {
    int pos[SFBMAX + 1];
    int bands;
    band_search_candidate item[SFBMAX][BAND_CANDIDATES];
    int coeff[BAND_CANDIDATES][SAMPLES_PER_GRANULE];
    int select_bands[SFBMAX];
    int select_count, fixed_bits;
    band_price_curve curve[SFBMAX];
} band_search_table;

static inline void
band_price_add(band_price_curve *p, int index, int bits, double cost)
{
    int const n = p->count++;
    p->index[n] = index;
    p->rate[n] = (double)bits;
    p->cost[n] = cost;
}

static inline void
band_search_mark_choices(band_search_table *t, int sfb, unsigned int mask)
{
    band_search_candidate const *a = t->item[sfb];
    band_price_curve *p = &t->curve[sfb];
    int c;
    p->count = 0;
    band_price_add(p, 0, a[0].bits, a[0].cost);
    if (mask) {
        t->select_bands[t->select_count++] = sfb;
        for (c = 1; mask; ++c, mask >>= 1) {
            if (mask & 1u)
                band_price_add(p, c, a[c].bits, a[c].cost);
        }
    }
    else
        t->fixed_bits += a[0].bits;
}

static inline int
band_price_best(band_price_curve const *p, double lambda)
{
    int best = 0, c;
    double score;
    if (p->count <= 1)
        return 0;
    score = p->cost[0] + lambda * p->rate[0];
    for (c = 1; c < p->count; ++c) {
        double const candidate = p->cost[c] + lambda * p->rate[c];
        if (candidate < score) {
            best = c;
            score = candidate;
        }
    }
    return best;
}

/** \internal \brief Ordinary stereo ABR/CBR eligibility.
 * \param gfc Encoder instance.
 * \return Nonzero for a supported average target and encoding mode. */
static int
stereo_rate_scope(lame_internal_flags const *gfc)
{
    SessionConfig_t const *cfg = &gfc->cfg;
    return cfg->channels_out == 2 && !cfg->free_format
        && (cfg->vbr == vbr_abr || cfg->vbr == vbr_off
#if LAME_ENABLE_MP3X
            || gfc->mp3x_enabled
#endif
            )
#if LAME_ENABLE_MP3PRO
        && !gfc->mp3pro_stream && !gfc->mp3pro_provider && !gfc->mp3pro_native_profile
#endif
        ;
}

/* Reordered short bands share a frequency range over three windows. */
static double
band_center_hz(lame_internal_flags const *gfc, gr_info const *gi, int sfb, int pos)
{
    if (gi->granule.block_type == SHORT_TYPE && sfb >= gi->granule.sfb_lmax) {
        int const b = gi->granule.sfb_smin + (sfb - gi->granule.sfb_lmax) / 3;
        return (gfc->scalefac_band.s[b] + gfc->scalefac_band.s[b+1])
            * (double)gfc->cfg.samplerate_out / 768.0;
    }
    return (2 * pos + gi->granule.width[sfb])
        * (double)gfc->cfg.samplerate_out / 2304.0;
}

static void
upper_band_mask(lame_internal_flags const *gfc, gr_info const *gi, LAME_FLOAT *xmin)
{
    int sfb, pos = 0;
    for (sfb = 0; sfb < gi->granule.psymax; ++sfb) {
        double const hz = band_center_hz(gfc, gi, sfb, pos);
        if (gi->granule.energy_above_cutoff[sfb] && hz >= 8000.0) {
            double const factor = (hz >= 12000.0 ? 0.50 : 0.78);
            xmin[sfb] = (LAME_FLOAT)(xmin[sfb] * factor);
        }
        pos += gi->granule.width[sfb];
    }
}


/* Quantize a diffuse band to a sparse set of unit coefficients. Preserve
 * its energy by matching the number of ones. Rank in a fixed histogram,
 * slightly favoring high-energy quads; no iterative full-Huffman trial. */
static int
sparse_band_quantize(gr_info const *gi, int *q, int pos, int end, int active,
             double step, double energy, double peak)
{
    unsigned char bin[SAMPLES_PER_GRANULE];
    int hist[16] = {0};
    double const n = energy / Max(step * step, 1e-30);
    int want, j, b, count = 0;
    if (active <= pos || n < 0.50 || n > (active-pos)*0.82
        || peak > 5.0 * step * step)
        return 0;
    want = Min(active-pos, Max(1, (int)(n + 0.5)));
    for (j = pos; j < end; j += 4) {
        int k;
        double qenergy = 0.0;
        double magnitude[4];
        int const stop = Min(j + 4, active);
        for (k = j; k < stop; ++k) {
            double const x = gi->granule.xr[k] / step;
            magnitude[k - j] = fabs(x);
            qenergy += x*x;
        }
        for (k = j; k < stop; ++k) {
            double const x = magnitude[k - j];
            b = Min(15, (int)(8.0 * (x + 0.08 * Min(qenergy, 4.0))));
            bin[k] = (unsigned char)b;
            ++hist[b];
        }
    }
    for (b = 15; b > 0 && count + hist[b] < want; --b)
        count += hist[b];
    want -= count;
    for (j = pos; j < active; ++j) {
        q[j] = bin[j] > b || (bin[j] == b && want > 0);
        if (bin[j] == b && q[j]) --want;
    }
    for (; j < end; ++j) q[j] = 0;
    return 1;
}


static int
local_quad_bits(gr_info const *gi, int const *q, int pos, int end)
{
    int j, a = 0, b = 0, last;
    if ((pos & 3) || (end & 3) || pos < gi->huffman.big_values)
        return -1;
    for (last = end; last > pos && !(q[last-1]|q[last-2]|q[last-3]|q[last-4]); last -= 4)
        ;
    for (j = pos; j < last; j += 4) {
        int p;
        if ((q[j]|q[j+1]|q[j+2]|q[j+3]) > 1)
            return -1;
        p = (q[j]<<3)|(q[j+1]<<2)|(q[j+2]<<1)|q[j+3];
        a += t32l[p];
        b += t33l[p];
    }
    return Min(a,b);
}

/** \internal \brief Cache local distortion and pair-code rate curves.
 * Each candidate is generated once; the price search only reads the cache.
 * Local Huffman costs are estimates of global costs, not a legal partition. */
static int
band_search_build(lame_internal_flags const *gfc, gr_info const *gi,
            LAME_FLOAT const *xmin, band_search_table *t)
{
    static const int offset[BAND_CANDIDATES] = {0, 0, 1, -1, 2, -2, 0, 1};
    int const protect_holes = !gfc->cfg.ATHonly;
    int pos = 0, sfb;

    t->select_count = t->fixed_bits = 0;
    t->bands = gi->granule.psymax;
    if (t->bands < 0 || t->bands > SFBMAX)
        return 0;
    for (sfb = 0; sfb < t->bands; ++sfb) {
        double x34[SAMPLES_PER_GRANULE];
        double energy = 0.0, peak = 0.0;
        double mass = 0.0, density = 0.0, mix = 0.0;
        double upper_weight = 0.0;
        double denom, weight, tone;
        int const width = gi->granule.width[sfb];
        int const sf = gi->quant.scalefac[sfb];
        int const step_index = sfb_quant_step(gi, sfb);
        int end, active_end, j, c;
        double const band_hz = band_center_hz(gfc, gi, sfb, pos);
        int protect_upper, search_band = 1;
        unsigned int select_mask = 0;

        if (width <= 0 || (width & 1) || width > SAMPLES_PER_GRANULE - pos
            || step_index < -Q_MAX2 || step_index >= Q_MAX || sf < 0)
            return 0;
        t->pos[sfb] = pos;
        end = pos + width;
        active_end = Min(end, gi->granule.max_nonzero_coeff + 1);
        if (gfc->qtables.simd.band_stats && active_end - pos >= (int)gfc->qtables.simd.band_min) {
            gfc->qtables.simd.band_stats(active_end - pos, gi->granule.xr + pos,
                                         &energy, &peak, &mass);
        }
        else for (j = pos; j < active_end; ++j) {
            double const x = fabs((double)gi->granule.xr[j]);
            double const e = x * x;
            energy += e;
            peak = Max(peak, e);
            mass += x;
        }
        /* A genuinely empty band has a single exact zero-cost, zero-bit
         * choice. Verify the base coefficient values, including the suffix. */
        if (energy == 0.0) {
            int nonzero = 0;
            for (j = pos; j < end; ++j)
                nonzero |= gi->quant.l3_enc[j];
            if (!nonzero) {
                band_search_candidate *a = t->item[sfb];
                memset(a, 0, sizeof(t->item[sfb]));
                memset(t->coeff[0] + pos, 0, width * sizeof(int));
                a[0].sf = sf;
                a[0].valid = 1;
                band_search_mark_choices(t, sfb, 0);
                pos = end;
                continue;
            }
        }
        denom = Max(1e-30, Max((double)xmin[sfb], 0.02 * energy));
        tone = peak / Max(energy, 1e-30);
        weight = gi->granule.energy_above_cutoff[sfb] ? 1.0 : 0.25;
        protect_upper = band_hz >= 8000.0 && gi->granule.energy_above_cutoff[sfb];
        if (protect_upper)
            weight *= (band_hz >= 12000.0 ? 1.65 : 1.25);
        if (gi->granule.energy_above_cutoff[sfb] && active_end > pos
            && energy > 1e-30) {
            /* Estimate how broad the band's energy is from the L1/L2
             * occupancy. A single prominent harmonic need not rule out
             * envelope preservation for the rest of the band. */
            double const presence = Max(0.0, Min(1.0, (band_hz - 800.0) / 1600.0))
                * Max(0.0, Min(1.0, (9000.0 - band_hz) / 2500.0));
            density = Max(0.0, Min(1.0, (mass * mass / ((active_end-pos)*energy) - 0.16) / 0.50));
            mix = (0.18 + 0.62 * density) * Max(0.0, Min(1.0, (band_hz - 3000.0) / 6000.0));
            mix *= 1.0 - 0.35 * presence;
            weight *= 1.0 + 0.24 * presence;
            /* Preserve diffuse upper-band energy without rewarding overshoot. */
            upper_weight = Max(0.0, Min(1.0, (band_hz - 8000.0) / 4000.0));
            weight *= 1.0 + 0.20 * upper_weight;
        }

        for (c = 0; c < BAND_CANDIDATES; ++c) {
            band_search_candidate *a = &t->item[sfb][c];
            int *q = t->coeff[c];
            int const new_sf = sf + offset[c];
            int const index = step_index - offset[c] * (1 << (gi->quant.scalefac_scale + 1));
            double step, factor, err = 0.0, reconstructed = 0.0, envelope;
            int bits = 0, last;
            a->valid = 0;
            if (c && (!search_band || energy <= 1e-30 || new_sf < 0
                || (offset[c] && (sfb >= gi->granule.sfbmax
                    || new_sf > (sfb < gi->granule.sfbdivide ? 15 : 7)))
                || index < -Q_MAX2 || index >= Q_MAX))
                continue;
            step = POW20(gfc, index);
            factor = c ? gfc->qtables.band_step_factor[index + Q_MAX2] : 0.0;
            if (c >= 6) {
                if (!protect_upper || (tone > 0.28
                    && !(density > 0.50)) || !sparse_band_quantize(gi, q, pos, end, active_end, step, energy, peak))
                    continue;
            }
            if ((c == 0 || c >= 6) && gfc->qtables.simd.band_distortion
                && active_end - pos >= (int)gfc->qtables.simd.band_min) {
                if (!c)
                    memcpy(q + pos, gi->quant.l3_enc + pos, width * sizeof(*q));
                if (!gfc->qtables.simd.band_distortion(active_end - pos,
                    gi->granule.xr + pos, q + pos, step, gfc->qtables.pow43,
                    &err, &reconstructed)) {
                    if (!c)
                        return 0;
                    continue;
                }
                /* The base may carry nonzero coefficients beyond the active
                 * MDCT suffix. Sparse candidates explicitly zero that suffix. */
                if (!c) {
                    for (j = active_end; j < end; ++j) {
                        int const k = q[j];
                        double y;
                        if (k < 0 || k > IXMAX_VAL)
                            return 0;
                        y = step * gfc->qtables.pow43[k];
                        err += y * y;
                        reconstructed += y * y;
                    }
                }
                j = end;
            }
            else if (c > 0 && c < 6 && active_end - pos >= (int)gfc->qtables.simd.band_min
                     && gfc->qtables.simd.band_quantize) {
                if (!gfc->qtables.simd.band_quantize(active_end - pos,
                    gi->granule.xr + pos, x34 + pos, factor, step, gfc->qtables.pow43,
                    q + pos, &err, &reconstructed))
                    continue;
                memset(q + active_end, 0, (end - active_end) * sizeof(*q));
                j = end;
            }
            else for (j = pos; j < end; ++j) {
                double const x = j < active_end ? fabs((double)gi->granule.xr[j]) : 0.0;
                double y;
                int k;
                if (c >= 6)
                    k = q[j];
                else
                if (!c)
                    k = gi->quant.l3_enc[j];
                else if (j >= active_end)
                    k = 0;
                else {
                    double const p = x34[j] * factor;
                    if (!(p >= 0.0 && p < IXMAX_VAL + 1.0))
                        break;
                    k = (int)p;
                    if (x > 0.5 * step * (gfc->qtables.pow43[k] + gfc->qtables.pow43[k + 1]))
                        ++k;
                }
                if (k < 0 || k > IXMAX_VAL)
                    break;
                q[j] = k;
                y = step * gfc->qtables.pow43[k];
                err += (x - y) * (x - y);
                reconstructed += y * y;
            }
            if (j != end) {
                if (!c)
                    return 0;
                continue;
            }
            /* Same coefficients at the same quantizer step have exactly the
             * same rate and objective. Keep their original candidate slots. */
            if (c == 1 || c >= 6) {
                int const first = c == 7 ? 2 : 0;
                int const final = c == 6 ? 1 : first;
                int same;
                for (same = first; same <= final; ++same)
                    if (t->item[sfb][same].valid &&
                        !memcmp(q + pos, t->coeff[same] + pos, (end - pos) * sizeof(*q)))
                        break;
                if (same <= final) {
                    *a = t->item[sfb][same];
                    continue;
                }
            }
            /* Exclude all-zero suffix pairs from the local rate proxy. */
            for (last = end; last > pos && !(q[last - 2] | q[last - 1]); last -= 2)
                ;
            if (protect_upper && (bits = local_quad_bits(gi, q, pos, end)) >= 0) {
                /* Exact local quad cost, never used as final frame rate. */
            }
            else {
                bits = 0;
                if (last > pos && gfc->choose_table(q + pos, q + last, &bits) < 0) {
                    if (!c)
                        return 0;
                    continue;
                }
            }
            envelope = (energy - reconstructed) / Max(energy + reconstructed, 1e-30);
            if (!c) {
                double const threshold = Max(1e-30, (double)xmin[sfb]);
                /* Skip masked, envelope-stable bands; no rate or sample-rate gate. */
                search_band = energy > threshold &&
                    (err > 0.30 * threshold || fabs(envelope) > 0.12);
                if (search_band) {
                    if (gfc->qtables.simd.band_power && active_end - pos >= (int)gfc->qtables.simd.band_min)
                        gfc->qtables.simd.band_power(active_end - pos, gi->granule.xr + pos, x34 + pos);
                    else
                        for (j = pos; j < active_end; ++j) {
                            double const x = fabs((double)gi->granule.xr[j]);
                            x34[j] = sqrt(x * sqrt(x));
                        }
                }
            }
            if (mix > 0.0) {
                double spectral = (1.3 + 2.5 * mix) * envelope * envelope
                    + (envelope > 0.0 ? 1.35 * mix * envelope : 0.85 * mix * envelope * envelope);
                if (upper_weight > 0.0)
                    spectral += upper_weight * mix * (envelope > 0.0
                        ? 1.10 * envelope + 0.8 * envelope * envelope
                        : 2.1 * envelope * envelope);
                a->cost = weight * ((0.80 + 0.25 * tone - 0.42 * mix) * log1p(err / denom)
                    + spectral + 0.15 * Min(err / Max(energy, 1e-30), 1.0));
            }
            else if (protect_upper && tone < 0.28)
                a->cost = weight * ((0.48 + 1.20 * tone) * log1p(err / denom)
                    + (3.4 - 2.0 * tone) * envelope * envelope
                    + 0.10 * Min(err / Max(energy, 1e-30), 1.0));
            else
            a->cost = weight * ((0.75 + 0.25 * tone) * log1p(err / denom)
                + (1.5 - 0.8 * tone) * envelope * envelope
                + 0.15 * Min(err / Max(energy, 1e-30), 1.0));
            if (protect_holes && gi->granule.energy_above_cutoff[sfb]) {
                double const threshold = Max(1e-30, (double)xmin[sfb]);
                /* Protect diffuse, audible upper-band dropouts. The ordinary
                 * objective already accounts for waveform masking violations. */
                double const hz = (pos + end) * (gfc->cfg.samplerate_out / 2304.0);
                if (gi->granule.block_type == NORM_TYPE && hz >= 5000.0
                    && energy > 2.0 * threshold) {
                    double const gate = Max(0.0, Min(1.0, (0.50 - tone) / 0.35));
                    double const hole = Max(0.0, envelope);
                    double const excess = Max(0.0, err / denom - 1.0);
                    a->cost += weight * gate * (0.65 * hole * hole
                        + 0.025 * Min(3.0, excess));
                }
            }
            a->bits = bits;
            a->sf = new_sf;
            a->valid = 1;
            /* An earlier choice of no greater rate and no greater
             * distortion cannot lose for a nonnegative bit price.
             * Keep the original slots for contextual Huffman analysis. */
            if (c && !(t->item[sfb][0].cost <= a->cost && t->item[sfb][0].bits <= a->bits))
                select_mask |= 1u << (c - 1);
        }
        band_search_mark_choices(t, sfb, select_mask);
        pos = end;
    }
    t->pos[t->bands] = pos;
    return 1;
}

/** \internal \brief Select independent bands at a common price per bit. */
static int
band_search_select(band_search_table const t[2], double lambda, int selected[2][SFBMAX],
             double *distortion)
{
    int bits = 0, ch, sfb;
    if (!selected) {
        for (ch = 0; ch < 2; ++ch) {
            int i;
            bits += t[ch].fixed_bits;
            for (i = 0; i < t[ch].select_count; ++i) {
                band_price_curve const *p = &t[ch].curve[t[ch].select_bands[i]];
                bits += (int)p->rate[band_price_best(p, lambda)];
            }
        }
        return bits;
    }
    *distortion = 0.0;
    for (ch = 0; ch < 2; ++ch) {
        for (sfb = 0; sfb < t[ch].bands; ++sfb) {
            band_price_curve const *p = &t[ch].curve[sfb];
            int const best = band_price_best(p, lambda);
            bits += (int)p->rate[best];
            selected[ch][sfb] = p->index[best];
            *distortion += p->cost[best];
        }
    }
    return bits;
}

/** \internal \brief Channel cap for exact pair-budget verification.
 * \param gfc Encoder instance.
 * \param target Two channel targets.
 * \param ch Current channel.
 * \return Legal channel bit ceiling; granule-pair cap is checked separately. */
static int
channel_bit_limit(lame_internal_flags const *gfc, int const target[2], int ch)
{
    int borrow = 32;
    if (gfc->cfg.vbr == vbr_abr)
        borrow = Max(32, Min(96, target[1 - ch] / 8));
    return Min(target[ch] + borrow, MAX_BITS_PER_CHANNEL);
}

/* Repeated joint trials often change only one channel or only its
 * scalefactors. The spectrum and initial quantizer state are immutable
 * throughout a granule search. Retain the last exact trial independently
 * for each channel; only overwrite coefficients in changed bands. */
typedef struct {
    gr_info gi;
    int choice[SFBMAX];
    int bits;
    int initialized;
    int huffman_valid;
} band_exact_trial;

static int
band_exact_count(lame_internal_flags const *gfc, gr_info const *base,
                 band_search_table const *table, int const *selected,
                 band_exact_trial *trial)
{
    gr_info *gi = &trial->gi;
    int sfb, changed = 0;
    int const initialized = trial->initialized;
    if (initialized &&
        !memcmp(trial->choice, selected, table->bands * sizeof(int)))
        return trial->bits;
    if (!initialized) {
        *gi = *base;
        trial->initialized = 1;
    }
    else {
        /* Scalefactor packing can adjust the quantizer metadata and SFs, but
         * neither it nor the exact Huffman recount modifies l3_enc. */
        memcpy(&gi->quant, &base->quant, offsetof(gr_quant, l3_enc));
    }
    for (sfb = 0; sfb < table->bands; ++sfb) {
        int const c = selected[sfb];
        gi->quant.scalefac[sfb] = table->item[sfb][c].sf;
        if (!initialized || c != trial->choice[sfb]) {
            int const start = table->pos[sfb];
            size_t const size = (table->pos[sfb + 1] - start) * sizeof(int);
            if (!changed && memcmp(gi->quant.l3_enc + start,
                                  table->coeff[c] + start, size))
                changed = 1;
            memcpy(gi->quant.l3_enc + start, table->coeff[c] + start, size);
        }
        trial->choice[sfb] = c;
    }
    if (changed)
        trial->huffman_valid = 0;
    if (scale_bitcount(gfc, gi)) {
        trial->bits = -1;
        return -1;
    }
    if (!trial->huffman_valid) {
        gi->huffman = base->huffman;
        gi->huffman.part2_3_length = noquant_count_bits(gfc, gi, 0);
        trial->huffman_valid = 1;
    }
    trial->bits = gi->huffman.part2_3_length + gi->quant.part2_length;
    return trial->bits;
}

#define INVALID_BAND_BITS 32767

/* Fixed legal partition of the current, already verified selection. */
typedef struct {
    int region[2];
    unsigned int htable[3];
    int big;
    int end;
    int count1_table;
} contextual_context;

typedef struct {
    band_price_curve curve[SFBMAX];
    int select_bands[SFBMAX];
    int select_count;
} contextual_cache;

/** \internal \brief Use the exact coding geometry of the current selection. */
static int
contextual_context_init(lame_internal_flags const *gfc, gr_info const *original,
                   gr_huffman const *h, contextual_context *ctx)
{
    int r;
    ctx->big = h->big_values;
    ctx->end = h->count1;
    ctx->count1_table = h->count1table_select;
    if (ctx->big < 0 || (ctx->big & 1) || ctx->end < ctx->big
        || ctx->end > SAMPLES_PER_GRANULE || ((ctx->end - ctx->big) & 3)
        || ctx->count1_table < 0 || ctx->count1_table > 1)
        return 0;
    if (original->granule.block_type == SHORT_TYPE) {
        ctx->region[0] = 3 * gfc->scalefac_band.s[3];
        ctx->region[1] = ctx->big;
    }
    else {
        int const r0 = h->region0_count + 1;
        int const r1 = r0 + h->region1_count + 1;
        if (ctx->big == 0) {
            ctx->region[0] = ctx->region[1] = 0;
        }
        else {
            if (r0 < 0 || r1 < r0 || r1 > SBMAX_l)
                return 0;
            ctx->region[0] = gfc->scalefac_band.l[r0];
            ctx->region[1] = gfc->scalefac_band.l[r1];
        }
    }
    ctx->region[0] = Min(ctx->region[0], ctx->big);
    ctx->region[1] = Min(ctx->region[1], ctx->big);
    for (r = 0; r < 3; ++r)
        ctx->htable[r] = resolve_huffman_table((unsigned int)h->table_select[r]);
    return 1;
}

/** Exact pair lengths for one fixed Huffman region, including sign
 * and escape bits. Region geometry and codebook metadata are invariant
 * during the search, so choose them once per run rather than per pair. */
static int
contextual_region_bits(unsigned int table, int const *candidate, int start, int end)
{
    struct huffcodetab const *h;
    int bits = 0, j;
    if (start >= end)
        return 0;
    if (table == 0) {
        for (j = start; j < end; j += 2)
            if (candidate[j] | candidate[j+1])
                return INVALID_BAND_BITS;
        return 0;
    }
    if (table >= 32 || table == 4 || table == 14)
        return INVALID_BAND_BITS;
    h = &ht[table];
    if (table < 16) {
        unsigned int const xlen = h->xlen;
        const uint8_t *const hlen = h->hlen;
        for (j = start; j < end; j += 2) {
            unsigned int const x = (unsigned int)candidate[j];
            unsigned int const y = (unsigned int)candidate[j+1];
            if (x >= xlen || y >= xlen)
                return INVALID_BAND_BITS;
            bits += hlen[x * xlen + y];
        }
    }
    else {
        unsigned int const limit = 15u + h->linmax;
        unsigned int const linbits = h->xlen;
        const uint8_t *const hlen = h->hlen;
        unsigned int nclamped = 0;
        for (j = start; j < end; j += 2) {
            unsigned int const x = (unsigned int)candidate[j];
            unsigned int const y = (unsigned int)candidate[j+1];
            if (x > limit || y > limit)
                return INVALID_BAND_BITS;
            bits += hlen[16u * Min(x, 15u) + Min(y, 15u)];
            nclamped += (x >= 15u) + (y >= 15u);
        }
        bits += linbits * nclamped;
    }
    return bits;
}

/** \internal \brief Cache the exact affected symbols for one band edit.
 * Quadruples that straddle a band use the current coefficients on the other
 * side. Joint edits can share such a quadruple; final recount is mandatory.
 * A candidate that cannot be represented in the fixed partition is skipped. */
static int
contextual_band_bits(contextual_context const *ctx, int const *current, int const *candidate,
               int start, int end)
{
    int bits = 0, j;
    int const pair_end = Min(end, ctx->big);
    int const quad_begin = Max(start, ctx->big);
    int const quad_end = Min(end, ctx->end);
    uint8_t const *quad_length = ctx->count1_table ? t33l : t32l;
    if (start < pair_end) {
        int begin = start;
        int r;
        for (r = 0; r < 3 && begin < pair_end; ++r) {
            int const stop = r < 2 ? Min(pair_end, ctx->region[r]) : pair_end;
            int n;
            if (begin >= stop)
                continue;
            n = contextual_region_bits(ctx->htable[r], candidate, begin, stop);
            if (n == INVALID_BAND_BITS)
                return n;
            bits += n;
            begin = stop;
        }
    }
    if (quad_begin < quad_end) {
        j = ctx->big + ((quad_begin - ctx->big) & ~3);
        for (; j < quad_end; j += 4) {
            unsigned int p;
            if (j >= start && j + 4 <= end) {
                unsigned int const a = (unsigned int)candidate[j];
                unsigned int const b = (unsigned int)candidate[j+1];
                unsigned int const c = (unsigned int)candidate[j+2];
                unsigned int const d = (unsigned int)candidate[j+3];
                if ((a | b | c | d) > 1)
                    return INVALID_BAND_BITS;
                p = (a << 3) | (b << 2) | (c << 1) | d;
            }
            else {
                int k;
                p = 0;
                for (k = j; k < j + 4; ++k) {
                    unsigned int const q = (unsigned int)(k >= start && k < end
                        ? candidate[k] : current[k]);
                    if (q > 1)
                        return INVALID_BAND_BITS;
                    p = (p << 1) | q;
                }
            }
            bits += quad_length[p];
        }
    }
    for (j = Max(start, ctx->end); j < end; ++j)
        if (candidate[j])
            return INVALID_BAND_BITS;
    return bits;
}

/** \internal \brief Check that existing scalefactor packing can store SF.
 * Convert the candidate from its original preflag convention first. Exact
 * packing is subsequently recomputed; using the current width is a ceiling. */
static int
contextual_sf_fits(gr_info const *original, gr_quant const *current, int sfb, int sf)
{
    int width;
    if (sfb >= original->granule.sfbmax)
        return 1;
    if (original->granule.block_type != SHORT_TYPE)
        sf += (original->quant.preflag - current->preflag) * pretab[sfb];
    if (current->scalefac_compress < 0 || current->scalefac_compress >= 16)
        return 0;
    width = sfb < original->granule.sfbdivide
        ? slen1_tab[current->scalefac_compress] : slen2_tab[current->scalefac_compress];
    return sf >= 0 && sf < (1 << width);
}

/** \internal \brief Record marginal bit deltas against verified cached band choice. */
static int
contextual_build(lame_internal_flags const *gfc, gr_info const *original,
            gr_quant const *current, gr_huffman const *h, band_search_table const *t,
            int const *choice, contextual_cache *cache, double *upper)
{
    contextual_context ctx;
    int sfb;
    if (!contextual_context_init(gfc, original, h, &ctx))
        return 0;
    if (contextual_band_bits(&ctx, current->l3_enc, current->l3_enc, 0,
                        SAMPLES_PER_GRANULE) != h->part2_3_length)
        return 0;

    cache->select_count = 0;
    for (sfb = 0; sfb < t->bands; ++sfb) {
        int const start = t->pos[sfb], end = t->pos[sfb + 1];
        int const old = choice[sfb];
        double const old_cost = t->item[sfb][old].cost;
        band_price_curve *p = &cache->curve[sfb];
        int origin = -1, c;
        p->count = 0;
        band_price_add(p, old, 0, old_cost);
        for (c = 0; c < BAND_CANDIDATES; ++c) {
            int n;
            if (c == old || !t->item[sfb][c].valid
                || !contextual_sf_fits(original, current, sfb, t->item[sfb][c].sf))
                continue;
            /* No full-band recount is needed when no compatible edit exists.
             * The full partition has already been checked above. */
            if (origin < 0) {
                origin = contextual_band_bits(&ctx, current->l3_enc, current->l3_enc,
                                             start, end);
                if (origin == INVALID_BAND_BITS)
                    return 0;
            }
            if (!memcmp(current->l3_enc + start, t->coeff[c] + start,
                        (end - start) * sizeof(int)))
                n = origin;
            else
                n = contextual_band_bits(&ctx, current->l3_enc, t->coeff[c], start, end);
            if (n != INVALID_BAND_BITS) {
                int const delta = n - origin;
                double const improvement = old_cost - t->item[sfb][c].cost;
                /* The current choice is the initial winner at any
                 * nonnegative bit price; candidates with neither a lower
                 * cost nor a lower rate can never replace it. */
                if (delta >= 0 && t->item[sfb][c].cost >= old_cost)
                    continue;
                band_price_add(p, c, delta, t->item[sfb][c].cost);
                if (delta > 0 && improvement > 0.0)
                    *upper = Max(*upper, improvement / delta);
            }
        }
        if (p->count > 1)
            cache->select_bands[cache->select_count++] = sfb;
    }
    return 1;
}

/** \internal \brief Read cached contextual deltas, sharing one bit price. */
static int
contextual_select(band_search_table const t[2], contextual_cache const cache[2],
             double lambda, int selected[2][SFBMAX], double *cost)
{
    int bits = 0, ch, sfb;
    if (!selected) {
        for (ch = 0; ch < 2; ++ch) {
            int i;
            for (i = 0; i < cache[ch].select_count; ++i) {
                band_price_curve const *p = &cache[ch].curve[cache[ch].select_bands[i]];
                bits += (int)p->rate[band_price_best(p, lambda)];
            }
        }
        return bits;
    }
    *cost = 0.0;
    for (ch = 0; ch < 2; ++ch) {
        for (sfb = 0; sfb < t[ch].bands; ++sfb) {
            band_price_curve const *p = &cache[ch].curve[sfb];
            int const best = band_price_best(p, lambda);
            bits += (int)p->rate[best];
            selected[ch][sfb] = p->index[best];
            *cost += p->cost[best];
        }
    }
    return bits;
}

/** \internal \brief Spend residual bits using exact contextual rate curves.
 * Retain the fully verified cached band choice unless another selection improves
 * the same loss under the exact original budget. At most three new trials.
 * The original scalefactor convention is restored before each recount. */
static int
contextual_refine(lame_internal_flags *gfc, gr_info const *base,
             band_search_table const table[2], int const target[2], int cap,
             int choice[2][SFBMAX], gr_quant best_quant[2],
             gr_huffman best_huff[2], double *best_cost, band_exact_trial trial[2])
{
    contextual_cache cache[2];
    int selected[2][SFBMAX] = {{0}};
    int previous[2][SFBMAX] = {{0}};
    int bits = 0, spare, ch, k, found = 0;
    double upper = 0.0, low = 0.0, high, cost;

    for (ch = 0; ch < 2; ++ch) {
        if (!contextual_build(gfc, &base[ch], &best_quant[ch], &best_huff[ch],
                         &table[ch], choice[ch], &cache[ch], &upper))
            return 0;
        bits += best_huff[ch].part2_3_length + best_quant[ch].part2_length;
    }
    spare = cap - bits;
    if (spare < 0)
        return 0;

    high = upper + 1e-8;
    if (contextual_select(table, cache, 0.0, NULL, NULL) <= spare)
        high = 0.0;
    else {
        for (k = 0; k < 8; ++k) {
            double const mid = 0.5 * (low + high);
            if (contextual_select(table, cache, mid, NULL, NULL) > spare)
                low = mid;
            else
                high = mid;
        }
    }

    /* Cache is anchored at the cached band choice, not at subsequently found trials. */
    memcpy(previous, choice, sizeof(previous));
    for (k = 0; k < 3; ++k) {
        static const double multiplier[3] = {1.0, 0.75, 1.5};
        static const double extra[3] = {0.0, 0.0, 0.001};
        int total = 0, ok = 1;
        (void)contextual_select(table, cache, high * multiplier[k] + extra[k],
                           selected, &cost);
        if (cost >= *best_cost || !memcmp(previous, selected, sizeof(selected)))
            continue;
        memcpy(previous, selected, sizeof(selected));
        for (ch = 0; ch < 2; ++ch) {
            int const n = band_exact_count(gfc, &base[ch], &table[ch], selected[ch], &trial[ch]);
            if (n < 0 || n > channel_bit_limit(gfc, target, ch)) {
                ok = 0;
                break;
            }
            total += n;
        }
        if (ok && total <= cap) {
            *best_cost = cost;
            found = 1;
            for (ch = 0; ch < 2; ++ch) {
                best_quant[ch] = trial[ch].gi.quant;
                best_huff[ch] = trial[ch].gi.huffman;
            }
            /* A feasible zero-price selection minimizes the cached loss. */
            if (high == 0.0 && k == 0)
                break;
        }
    }
    return found;
}

/** \internal \brief Restrict adaptive reservoir policy to the band-search scope. */
static int
reservoir_feedback_active(lame_internal_flags const *gfc)
{
    SessionConfig_t const *cfg = &gfc->cfg;
    if (!stereo_rate_scope(gfc) || cfg->disable_reservoir)
        return 0;
    if (cfg->vbr == vbr_abr)
        return 1;
    /* CBR uses granule feedback only when no frame plan is available. */
    return gfc->sv_enc.lookahead_count == 0;
}

/** \internal \brief Nominal frame budget in bit-Hz units (no rate rounding). */
static int64_t
reservoir_feedback_nominal(lame_internal_flags const *gfc)
{
    return (int64_t)gfc->cfg.vbr_avg_bitrate_kbps * 1000
        * SAMPLES_PER_GRANULE * gfc->cfg.mode_gr;
}

/** \internal \brief Causal physical ABR rate feedback, bounded to eight frames. */
static void
reservoir_feedback_credit_update(lame_internal_flags *gfc)
{
    int64_t const nominal = reservoir_feedback_nominal(gfc);
    int64_t const physical = (int64_t)getframebits(gfc) * gfc->cfg.samplerate_out;
    int64_t const credit = gfc->sv_enc.reservoir_feedback_abr_credit + nominal - physical;
    gfc->sv_enc.reservoir_feedback_abr_credit = Max(-8 * nominal, Min(8 * nominal, credit));
}

/** \internal \brief Mild controller for the existing ABR allocation factor. */
static LAME_FLOAT
reservoir_feedback_abr_factor(lame_internal_flags const *gfc, LAME_FLOAT factor)
{
    EncStateVar_t const *esv = &gfc->sv_enc;
    double const credit = (double)esv->reservoir_feedback_abr_credit
        / (double)reservoir_feedback_nominal(gfc);
    double desired = 0.0;
    if (esv->lookahead_count > 1) {
        static double const weight[LOOKAHEAD_FRAMES] = {
            1.0, 1.0 / 2.0, 1.0 / 3.0, 1.0 / 4.0, 1.0 / 5.0, 1.0 / 6.0, 1.0 / 7.0, 1.0 / 8.0,
            1.0 / 9.0, 1.0 / 10.0, 1.0 / 11.0, 1.0 / 12.0, 1.0 / 13.0, 1.0 / 14.0, 1.0 / 15.0, 1.0 / 16.0,
            1.0 / 17.0, 1.0 / 18.0, 1.0 / 19.0, 1.0 / 20.0, 1.0 / 21.0, 1.0 / 22.0, 1.0 / 23.0, 1.0 / 24.0,
            1.0 / 25.0, 1.0 / 26.0, 1.0 / 27.0, 1.0 / 28.0, 1.0 / 29.0, 1.0 / 30.0, 1.0 / 31.0, 1.0 / 32.0
        };
        double const current = esv->lookahead_demand[esv->lookahead_head];
        double weighted = 0.0, weights = 0.0;
        int i;
        /* Use the same weights and accumulate in the original order. */
        for (i = 1; i < esv->lookahead_count; ++i) {
            double const w = weight[i];
            weighted += w * esv->lookahead_demand[(esv->lookahead_head + i) % LOOKAHEAD_FRAMES];
            weights += w;
        }
        weighted /= weights;
        desired = Max(-2.0, Min(2.0, 3.0 * (weighted - current) / (weighted + current + 256.0)));
    }
    {
        /* Normalize the credit to nominal frame capacity.  A smooth,
         * bounded response corrects sustained rate error without abrupt
         * gain changes at any particular bitrate. */
        double const error = credit - desired;
        double const correction = 0.16 * error / (4.0 + fabs(error));
        return (LAME_FLOAT)Max(0.70, Min(1.14, factor + correction));
    }
}

/** \internal \brief CBR reserve immediately before the current granule.
 * ResvAdjust subtracts used bits before ResvFrameEnd credits frame capacity.
 * Use the same first-granule compensation as ResvMaxBits. */
static int
reservoir_feedback_cbr_reserve(lame_internal_flags const *gfc, int gr, int mean_bits)
{
    return Max(0, Min(gfc->sv_enc.ResvMax, gfc->sv_enc.ResvSize + gr * mean_bits));
}

/** \internal \brief Small PE-based redistribution within the existing limit.
 * Both granules' PE is already known; no new lookahead or quantization.
 * Protect a harder second granule, and use spare capacity for difficult
 * current granules when the reservoir is well filled. */
static void
reservoir_feedback_cbr_target(lame_internal_flags const *gfc, const LAME_FLOAT pe[2][2],
                 int gr, int mean_bits, int max_bits, int target[2])
{
    int const resvmax = gfc->sv_enc.ResvMax;
    int const used = target[0] + target[1];
    double const current = Max(0.0, (double)pe[gr][0]) + Max(0.0, (double)pe[gr][1]);
    double const other = Max(0.0, (double)pe[1 - gr][0]) + Max(0.0, (double)pe[1 - gr][1]);
    int const short_block = gfc->l3_side.tt[gr][0].granule.block_type == SHORT_TYPE
        || gfc->l3_side.tt[gr][1].granule.block_type == SHORT_TYPE;
    int reserve, shift = 0, sum, left;
    if (resvmax <= 0 || used <= 0)
        return;
    reserve = reservoir_feedback_cbr_reserve(gfc, gr, mean_bits);
    if (gr == 0 && !short_block && other > 1.3 * current && reserve < resvmax * 3 / 4) {
        shift = -Min(32, mean_bits / 24);
    }
    else if (current > 1200.0 && reserve > resvmax / 2
             && (short_block || current >= other || reserve > resvmax * 3 / 4)) {
        shift = Min(80, mean_bits / 12);
        if (reserve < resvmax * 3 / 4)
            shift /= 2;
    }
    if (!shift)
        return;
    sum = Max(0, Min(Min(max_bits, MAX_BITS_PER_GRANULE), used + shift));
    left = (sum * target[0] + used / 2) / used;
    target[0] = Max(0, Min(MAX_BITS_PER_CHANNEL, left));
    target[1] = Max(0, Min(MAX_BITS_PER_CHANNEL, sum - target[0]));
}

/** \internal \brief Inspect already-computed band curves for bit opportunity.
 * A positive-rate change is useful when it improves the same cached band loss.
 * The bounded price threshold avoids spending additional bits on bands
 * whose cached candidates do not offer a meaningful distortion reduction. */
static int
reservoir_feedback_extra(lame_internal_flags const *gfc, band_search_table const table[2],
            int gr, int mean_bits)
{
    double opportunity = 0.0;
    int ch, sfb, c, urgent;
    for (ch = 0; ch < 2; ++ch) {
        for (sfb = 0; sfb < table[ch].bands; ++sfb) {
            band_search_candidate const *a = table[ch].item[sfb];
            double best = 0.0;
            for (c = 1; c < BAND_CANDIDATES; ++c) {
                if (a[c].valid && a[c].bits > a[0].bits && a[c].cost < a[0].cost) {
                    double const slope = (a[0].cost - a[c].cost) / (8 + a[c].bits - a[0].bits);
                    best = Max(best, slope);
                }
            }
            opportunity += best;
        }
    }
    urgent = opportunity >= 0.08
        || gfc->l3_side.tt[gr][0].granule.block_type == SHORT_TYPE
        || gfc->l3_side.tt[gr][1].granule.block_type == SHORT_TYPE;
    if (gfc->cfg.vbr == vbr_abr) {
        int64_t const nominal = reservoir_feedback_nominal(gfc);
        int64_t const credit = gfc->sv_enc.reservoir_feedback_abr_credit;
        if (opportunity < 0.025 || credit <= nominal / 2)
            return 0;
        return urgent && credit > nominal * 2 ? 40 : 16;
    }
    else {
        int const resvmax = gfc->sv_enc.ResvMax;
        int reserve;
        if (resvmax <= 0)
            return 24;
        reserve = reservoir_feedback_cbr_reserve(gfc, gr, mean_bits);
        if (reserve < resvmax / 4)
            return urgent ? 24 : 12;
        if (reserve > resvmax * 3 / 4)
            return urgent ? 80 : 40;
        if (reserve > resvmax / 2 && urgent)
            return 48;
    }
    return 24;
}


/* Dynamic program on cached PE demand. The only future per-frame cost is
 * a convex normalized rate proxy; no future quantizer runs. */
/** \internal \brief Plan a CBR main-data budget from cached frame demands.
 * \param gfc Encoder; \param mean_bits Nominal granule bits.
 * \param capacity Legal current-frame limit; \return Frame target bits. */
static int
lookahead_plan(lame_internal_flags const *gfc, int mean_bits, int capacity)
{
    EncStateVar_t const *esv = &gfc->sv_enc;
    enum { STATES = 32, MOVES = 4 };
    int const step = 128;
    int const maxstate = Min(STATES - 1, esv->ResvMax / step);
    int const actual = Max(0, Min(maxstate, esv->ResvSize / step));
    int const frame_bits = Max(128, mean_bits * gfc->cfg.mode_gr);
    /* The reservoir can transport only a finite number of frames' worth of
     * bits. Adapt the planning horizon to that physical capacity, not bitrate. */
    int const depth = Min(esv->lookahead_count, Min(LOOKAHEAD_FRAMES,
        6 + (5 * esv->ResvMax + frame_bits - 1) / frame_bits));
    double row0[STATES + 2 * MOVES], row1[STATES + 2 * MOVES];
    double *tail = row0 + MOVES, *next = row1 + MOVES;
    double average = 0.0;
    /* Ordinary CBR has at most two physical frame sizes (padding).
     * MP3X uses variable ancillary payloads, so this two-entry cache may
     * also be replaced as different actual payload budgets are visited.
     * Cache quotients, not squares, retaining the exact cost expressions. */
    int nominal_cache[2] = { -1, -1 };
    double rate_cache[2][2 * MOVES + 1];
    int f, r, d, best_move = 0;

    if (depth < 2 || maxstate < 2)
        return Min(capacity, frame_bits);
    for (f = 0; f < depth; ++f)
        average += esv->lookahead_demand[(esv->lookahead_head + f) % LOOKAHEAD_FRAMES];
    average = Max(64., average / depth);

    /* A padded row lets the transition loop read all states contiguously.
     * Illegal states have the original unreachable cost, 1e30. Since
     * transition costs are nonnegative, they can never win. */
    for (r = -MOVES; r < 0; ++r)
        tail[r] = next[r] = 1e30;
    for (r = maxstate + 1; r <= maxstate + MOVES; ++r)
        tail[r] = next[r] = 1e30;
    for (r = 0; r <= maxstate; ++r)
        tail[r] = esv->lookahead_flushing && depth == esv->lookahead_count ? 0.0
            : 0.03 * Max(0, 6 - r);
    for (f = depth - 1; f >= 0; --f) {
        int const index = (esv->lookahead_head + f) % LOOKAHEAD_FRAMES;
#if LAME_ENABLE_MP3X
        int const ancillary = gfc->mp3x_enabled ? esv->lookahead_mp3x_bytes[index] : 0;
#else
        int const ancillary = 0;
#endif
        int const nominal = 8 * (esv->lookahead_bytes[index] - gfc->cfg.sideinfo_len - ancillary);
        int const limit = Min(MOVES, (nominal - nominal / 2) / step);
        double const relative = Max(0.20, Min(3.0,
            (esv->lookahead_demand[index] + 128.0) / (average + 128.0)));
        double const difficulty = relative * (0.85 + 0.15 * relative);
        double cost[2 * MOVES + 1];
        int const cache = nominal == nominal_cache[0] || nominal_cache[0] < 0 ? 0 : 1;
        if (nominal != nominal_cache[cache]) {
            for (d = -MOVES; d <= limit; ++d)
                rate_cache[cache][d + MOVES] = (double)nominal / Max(nominal - d * step, nominal / 2);
            nominal_cache[cache] = nominal;
        }
        for (d = -MOVES; d <= limit; ++d) {
            double const rate = rate_cache[cache][d + MOVES];
            cost[d + MOVES] = difficulty * rate * rate + 0.004 * abs(d);
        }
        /* Only the actual initial state needs a choice; no other entries
         * of the final row can influence the returned budget. */
        if (f == 0) {
            double best = 1e30;
            for (d = -Min(MOVES, actual); d <= Min(limit, maxstate - actual); ++d) {
                double const v = cost[d + MOVES] + tail[actual + d];
                if (v < best) {
                    best = v;
                    best_move = d;
                }
            }
        }
        else {
            for (r = 0; r <= maxstate; ++r)
                next[r] = 1e30;
            for (d = -MOVES; d <= limit; ++d) {
                double const penalty = cost[d + MOVES];
                for (r = 0; r <= maxstate; ++r) {
                    double const v = penalty + tail[r + d];
                    next[r] = Min(v, next[r]);
                }
            }
            {
                double *swap = tail;
                tail = next;
                next = swap;
            }
        }
    }
    return Max(128, Min(capacity, gfc->cfg.mode_gr * mean_bits - best_move * step));
}

static void
lookahead_target(lame_internal_flags const *gfc, const LAME_FLOAT pe[2][2],
              int gr, int max_bits, int plan, int reserve_start, int target[2])
{
    int const sum = target[0] + target[1];
    int want;
    if (sum <= 0 || plan <= 0)
        return;
    if (gfc->cfg.mode_gr == 1)
        want = plan;
    else if (!gr) {
        double const a = 200. + Max(0., (double)pe[0][0]) + Max(0., (double)pe[0][1]);
        double const b = 200. + Max(0., (double)pe[1][0]) + Max(0., (double)pe[1][1]);
        want = (int)(plan * Max(0.32, Min(0.68, a/(a+b))));
    }
    else
        want = plan - (reserve_start - gfc->sv_enc.ResvSize);
    want = Max(0, Min(Min(max_bits, MAX_BITS_PER_GRANULE), want));
    target[0] = Min(MAX_BITS_PER_CHANNEL, (int)((int64_t)want*target[0]/sum));
    target[1] = Min(MAX_BITS_PER_CHANNEL, want-target[0]);
}

/** \internal \brief Check cached selections against actual MPEG bit costs.
 * Refine both channels together, with unchanged gains and reservoir policy.
 * The cached band search allows zero extra ABR / 24 extra CBR bits; reservoir feedback can
 * adapt that cap within the existing target. A failed or worse exact trial
 * never modifies the original granule. */
static void
band_search_refine(lame_internal_flags *gfc, int gr, LAME_FLOAT xmin[2][SFBMAX],
             int const valid[2], int const target[2], int mean_bits)
{
    band_search_table table[2];
    band_exact_trial trial[2];
    gr_quant best_quant[2];
    gr_huffman best_huff[2];
    gr_info *base = gfc->l3_side.tt[gr];
    double best_cost = 0.0, low = 0.0, high = 8.0, cost;
    int selected[2][SFBMAX] = {{0}};
    int previous[2][SFBMAX] = {{0}};
    int best_selected[2][SFBMAX] = {{0}};
    int base_bits = 0, proxy = 0, cap, estimate, ch, sfb, k, found = 0;

    if (!valid[0] || !valid[1])
        return;
    for (ch = 0; ch < 2; ++ch) {
        trial[ch].initialized = 0;
        trial[ch].huffman_valid = 0;
        if (!band_search_build(gfc, &base[ch], xmin[ch], &table[ch]))
            return;
        base_bits += base[ch].huffman.part2_3_length + base[ch].quant.part2_length;
        for (sfb = 0; sfb < table[ch].bands; ++sfb) {
            proxy += table[ch].item[sfb][0].bits;
            best_cost += table[ch].item[sfb][0].cost;
        }
    }
    cap = Min(Min(target[0] + target[1], MAX_BITS_PER_GRANULE),
              base_bits + (gfc->cfg.vbr == vbr_abr ? 0 : 24));
    if (reservoir_feedback_active(gfc)) {
        int const extra = reservoir_feedback_extra(gfc, table, gr, mean_bits);
        cap = Min(Min(target[0] + target[1], MAX_BITS_PER_GRANULE), base_bits + extra);
    }
    if (base_bits > cap)
        return;
    estimate = proxy + cap - base_bits;
    if (band_search_select(table, 0.0, NULL, NULL) <= estimate)
        high = 0.0;
    else {
        for (k = 0; k < 12; ++k) {
            double const mid = 0.5 * (low + high);
            if (band_search_select(table, mid, NULL, NULL) > estimate)
                low = mid;
            else
                high = mid;
        }
    }

    /* Exact rate verification for a bounded set of prices around the root. */
    for (k = 0; k < 6; ++k) {
        static const double multiplier[6] = {1.0, 1.4, 2.0, 0.75, 3.0, 1.0};
        static const double extra[6] = {0.0, 0.002, 0.01, 0.0, 0.025, 0.05};
        int total = 0, ok = 1;
        (void) band_search_select(table, high * multiplier[k] + extra[k], selected, &cost);
        if (cost >= best_cost || !memcmp(selected, previous, sizeof(selected)))
            continue;
        memcpy(previous, selected, sizeof(selected));
        for (ch = 0; ch < 2; ++ch) {
            int const bits = band_exact_count(gfc, &base[ch], &table[ch], selected[ch], &trial[ch]);
            if (bits < 0 || bits > channel_bit_limit(gfc, target, ch)) {
                ok = 0;
                break;
            }
            total += bits;
        }
        if (ok && total <= cap) {
            best_cost = cost;
            found = 1;
            memcpy(best_selected, selected, sizeof(best_selected));
            for (ch = 0; ch < 2; ++ch) {
                best_quant[ch] = trial[ch].gi.quant;
                best_huff[ch] = trial[ch].gi.huffman;
            }
        }
    }
    if (gfc->cfg.vbr == vbr_abr) {
        if (!found) {
            for (ch = 0; ch < 2; ++ch) {
                best_quant[ch] = base[ch].quant;
                best_huff[ch] = base[ch].huffman;
            }
        }
        if (contextual_refine(gfc, base, table, target, cap, best_selected,
                         best_quant, best_huff, &best_cost, trial))
            found = 1;
    }
    if (found) {
        for (ch = 0; ch < 2; ++ch) {
            base[ch].quant = best_quant[ch];
            base[ch].huffman = best_huff[ch];
        }
    }
}

/************************************************************************
 *
 *      get_framebits()
 *
 *  Robert Hegemann 2000-09-05
 *
 *  calculates how many bits each bitrate would provide
 *
 ************************************************************************/

static void
get_framebits(lame_internal_flags * gfc, int frameBits[15])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *const eov = &gfc->ov_enc;
    int     bitsPerFrame, i;

    eov->bitrate_index = 1;

    for (i = 1; i <= cfg->vbr_max_bitrate_index; i++) {
        eov->bitrate_index = i;
        frameBits[i] = ResvFrameBegin(gfc, &bitsPerFrame);
#if LAME_ENABLE_MP3PRO
        if(gfc->mp3pro_stream && frameBits[i] < 64 * cfg->channels_out)
            frameBits[i] = -1;
#endif
    }
}


/*********************************************************************
 *
 *      VBR_prepare()
 *
 *  2000-09-04 Robert Hegemann
 *
 *  * converts LR to MS coding when necessary
 *  * calculates allowed/adjusted quantization noise amounts
 *  * detects analog silent frames
 *
 *  some remarks:
 *  - lower masking depending on Quality setting
 *  - quality control together with adjusted ATH MDCT scaling
 *    on lower quality setting allocate more noise from
 *    ATH masking, and on higher quality setting allocate
 *    less noise from ATH masking.
 *  - experiments show that going more than 2dB over GPSYCHO's
 *    limits ends up in very annoying artefacts
 *
 *********************************************************************/

/* RH: this one needs to be overhauled sometime */

/**
 * \internal
 * \brief Sets the masking_lower factor of a granule and channel from the
 *        masking adjustment of its block type.
 * \param gfc       the encoder state; receives sv_qnt.masking_lower.
 * \param cod_info  the granule and channel.
 * \param adjust    subtracted from the masking adjustment, in dB.
 */
static void
set_masking_lower(lame_internal_flags * gfc, gr_info const *cod_info, LAME_FLOAT adjust)
{
    LAME_FLOAT   masking_lower_db;

    if (cod_info->granule.block_type != SHORT_TYPE) { /* NORM, START or STOP type */
        masking_lower_db = gfc->sv_qnt.mask_adjust - adjust;
    }
    else {
        masking_lower_db = gfc->sv_qnt.mask_adjust_short - adjust;
    }
    gfc->sv_qnt.masking_lower = pow(10.0, masking_lower_db * 0.1);
}

/**
 * \internal
 * \brief Scales the bit budget of every granule and channel down in
 *        proportion, when their sum is above the limit of the frame.
 * \param cfg       the session; gives the granule and channel counts.
 * \param max_bits  the budgets.
 * \param bits      their sum.
 * \param limit     the bits that the frame can hold.
 */
static void
scale_max_bits(SessionConfig_t const *cfg, int max_bits[2][2], int bits, int limit)
{
    int     gr, ch;

    for (gr = 0; gr < cfg->mode_gr; gr++) {
        for (ch = 0; ch < cfg->channels_out; ch++) {
            if (bits > limit && bits > 0) {
                max_bits[gr][ch] *= limit;
                max_bits[gr][ch] /= bits;
            }
        }
    }
}

static int
VBR_new_prepare(lame_internal_flags * gfc,
                const LAME_FLOAT pe[2][2], const III_psy_ratio ratio[2][2],
                LAME_FLOAT l3_xmin[2][2][SFBMAX], int frameBits[16], int max_bits[2][2],
                int* max_resv, LAME_UNUSED int max_only)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *const eov = &gfc->ov_enc;

    int     gr, ch;
    int     analog_silence = 1;
    int     avg, bits = 0;
    int     maximum_framebits;

    if (!cfg->free_format) {
        eov->bitrate_index = cfg->vbr_max_bitrate_index;
        maximum_framebits = ResvFrameBegin(gfc, &avg);
        *max_resv = gfc->sv_enc.ResvMax;
#if LAME_ENABLE_MP3X
        if ( max_only && gfc->mp3x_enabled && cfg->vbr == vbr_mtrh &&
             cfg->version == 1 && cfg->mode_gr == 2 &&
             ( cfg->samplerate_out == 32000 || cfg->samplerate_out == 44100 ||
               cfg->samplerate_out == 48000 ) &&
             cfg->vbr_max_bitrate_index >= 5 && cfg->vbr_max_bitrate_index <= 14 &&
             !gfc->sv_enc.internal_error
#if LAME_ENABLE_MP3PRO
             && !gfc->mp3pro_stream && !gfc->mp3pro_provider && !gfc->mp3pro_native_profile
#endif
             ) {
            /* The provisional trial only consumes the maximum frame budget.
             * ResvFrameBegin replaces ResvMax, resvDrain_pre and pinfo on
             * each call, so the first max call already produces the exact
             * final state and value of a full ascending bitrate scan. */
            frameBits[cfg->vbr_max_bitrate_index] = maximum_framebits;
        }
        else
#endif
        {
            get_framebits(gfc, frameBits);
            maximum_framebits = frameBits[cfg->vbr_max_bitrate_index];
        }
    }
    else {
        eov->bitrate_index = 0;
        maximum_framebits = ResvFrameBegin(gfc, &avg);
        frameBits[0] = maximum_framebits;
        *max_resv = gfc->sv_enc.ResvMax;
    }

    gfc->sv_qnt.masking_lower = pow(10.0, gfc->sv_qnt.mask_adjust * 0.1);
    for (gr = 0; gr < cfg->mode_gr; gr++) {
        (void) on_pe(gfc, pe, max_bits[gr], avg, gr, 0);
        if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
            ms_convert(gfc, gr);
        }
        for (ch = 0; ch < cfg->channels_out; ++ch) {
            gr_info *const cod_info = &gfc->l3_side.tt[gr][ch];

            init_outer_loop(gfc, cod_info);
            if (0 != calc_xmin(gfc, &ratio[gr][ch], cod_info, l3_xmin[gr][ch]))
                analog_silence = 0;

            bits += max_bits[gr][ch];
        }
    }
    scale_max_bits(cfg, max_bits, bits, maximum_framebits);
    if (analog_silence) {
        *max_resv = 0;
    }
    return analog_silence;
}

#if LAME_ENABLE_MP3X
/* Only cache values when evaluation of the weight is already in double
 * precision. This preserves the rounding of the original expression on
 * targets with excess floating-point evaluation precision. */
#if ( defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
      ( !defined(_M_IX86) || ( defined(_M_IX86_FP) && _M_IX86_FP >= 2 ) ) ) || \
    ( defined(_MSC_VER) && ( defined(_M_X64) || defined(_M_ARM64) ) )
#define MP3X_VBR_CACHE_WEIGHTS 1
#else
#define MP3X_VBR_CACHE_WEIGHTS 0
#endif
#define MP3X_VBR_WEIGHT_COUNT 512

#if MP3X_VBR_CACHE_WEIGHTS
/** \internal \brief Reuse the exact native log1p weight within the current frame.
 * \param weights Frame-local, initially zero weight cache.
 * \param ix Magnitude of a quantized symbol; positive only.
 * \return The native quantized-symbol weight. */
static inline double
mp3x_vbr_symbol_weight(double weights[MP3X_VBR_WEIGHT_COUNT], unsigned int ix)
{
    if ( ix < MP3X_VBR_WEIGHT_COUNT ) {
        double weight = weights[ix];
        /* The original weight is strictly positive, so zero denotes a miss. */
        if ( weight == 0.0 ) {
            weight = 1.0 + log1p((double)ix);
            weights[ix] = weight;
        }
        return weight;
    }
    return 1.0 + log1p((double)ix);
}
#else
#define mp3x_vbr_symbol_weight(weights, ix) (1.0 + log1p((double)(ix)))
#endif

/** \internal \brief Allocate the native quantizer's actual main-data demand
 * across frequency using quantized-symbol complexity.
 * \param gfc Encoder; \param gi Quantized granule;
 * \param retained Cumulative demand by crossover line (0..192).
 * \param weights Frame-local cache shared across granules and channels. */
static void
mp3x_vbr_spectrum_demand(const lame_internal_flags *gfc, const gr_info *gi,
                         double retained[193], LAME_UNUSED double *weights)
{
    int offset = 0, sfb, k, end;
    double sum = 0.0;
    memset(retained, 0, 193 * sizeof(*retained));
    if (gi->granule.block_type == SHORT_TYPE) {
        end = gi->granule.sfb_lmax + 3 * (SBMAX_s - gi->granule.sfb_smin);
        for (sfb = 0; sfb < end; ++sfb) {
            int const width = gi->granule.width[sfb];
            int const is_long = sfb < gi->granule.sfb_lmax;
            int const start = is_long ? gfc->scalefac_band.l[sfb] :
                gfc->scalefac_band.s[gi->granule.sfb_smin + (sfb - gi->granule.sfb_lmax) / 3];
            for (k = 0; k < width && offset < SAMPLES_PER_GRANULE; ++k, ++offset) {
                unsigned const ix = (unsigned)gi->quant.l3_enc[offset];
                int const line = 1 + (is_long ? (start + k) / 3 : start + k);
                if (line <= 192 && ix)
                    retained[line] += mp3x_vbr_symbol_weight(weights, ix);
            }
        }
    }
    else {
        for (k = 0; k < SAMPLES_PER_GRANULE; ++k) {
            unsigned const ix = (unsigned)gi->quant.l3_enc[k];
            if (ix)
                retained[1 + k / 3] += mp3x_vbr_symbol_weight(weights, ix);
        }
    }
    for (k = 1; k <= 192; ++k) {
        sum += retained[k];
        retained[k] = sum;
    }
    if (sum > 0.0) {
        for (k = 1; k <= 192; ++k) {
            double const fraction = retained[k] / sum;
            retained[k] = gi->huffman.part2_3_length * fraction
                + gi->quant.part2_length * (0.6 + 0.4 * fraction);
        }
    }
}

/** \internal \brief Estimate native VBR bit demand on an unmodified spectrum.
 * The actual encode uses the common MP3X crossover and core allocation.
 * A queued frame cannot borrow from a future, not-yet-known reservoir.
 * \param gfc Encoder; \param pe Perceptual entropy;
 * \param ratio Psychoacoustic bands; \param retained Optional cumulative spectral
 * demand by granule/channel and cutoff (NULL skips only this extraction);
 * \return Required main-data bits or -1. */
int
mp3x_vbr_demand(lame_internal_flags *gfc, const LAME_FLOAT pe[2][2],
                const III_psy_ratio ratio[2][2], double retained[2][2][193])
{
    SessionConfig_t const *cfg = &gfc->cfg;
    III_side_info_t saved_side = gfc->l3_side;
    QntStateVar_t saved_qnt = gfc->sv_qnt;
    ATH_t saved_ath = *gfc->ATH;
    int const saved_index = gfc->ov_enc.bitrate_index;
    int const saved_padding = gfc->ov_enc.padding;
    int const saved_resv = gfc->sv_enc.ResvSize;
    int const saved_max = gfc->sv_enc.ResvMax;
    int const saved_packet = gfc->mp3x_packet_size;
    int const saved_pinfo_mean = gfc->pinfo ? gfc->pinfo->mean_bits : 0;
    int const saved_pinfo_resv = gfc->pinfo ? gfc->pinfo->resvsize : 0;
    LAME_FLOAT xmin[2][2][SFBMAX];
    LAME_FLOAT xrpow[2][2][SAMPLES_PER_GRANULE];
    int frameBits[16], max_bits[2][2], ignored, gr, ch, used_bits;

    gfc->ov_enc.padding = 0;
    gfc->sv_enc.ResvSize = 0;
    gfc->mp3x_packet_size = 0;
    memset(xrpow, 0, sizeof(xrpow));
    (void)VBR_new_prepare(gfc, pe, ratio, xmin, frameBits, max_bits, &ignored, 1);
    for (gr = 0; gr < cfg->mode_gr; ++gr) {
        for (ch = 0; ch < cfg->channels_out; ++ch) {
            gr_info *const gi = &gfc->l3_side.tt[gr][ch];
            int sb;
            /* Trial only: at relaxed V-quality settings allow more
             * quantization noise in the estimate. The real core uses its
             * original masked spectrum and actual physical budget. */
            for (sb = 0; sb < gi->granule.psymax; ++sb)
                xmin[gr][ch][sb] = (LAME_FLOAT)(xmin[gr][ch][sb] * gfc->mp3x_vbr_demand_scale);
            if (!init_xrpow(gfc, gi, xrpow[gr][ch]))
                max_bits[gr][ch] = 0;
        }
    }
    used_bits = VBR_encode_frame(gfc,
        (const LAME_FLOAT (*)[2][SAMPLES_PER_GRANULE])xrpow,
        (const LAME_FLOAT (*)[2][SFBMAX])xmin, (const int (*)[2])max_bits);
    if (retained && !gfc->sv_enc.internal_error) {
#if MP3X_VBR_CACHE_WEIGHTS
        /* One bounded cache per trial frame, including every coded channel.
         * No persistent rounding-state dependency or shared mutable state. */
        double weights[MP3X_VBR_WEIGHT_COUNT] = { 0.0 };
#else
        double *weights = NULL;
#endif
        for (gr = 0; gr < cfg->mode_gr; ++gr)
            for (ch = 0; ch < cfg->channels_out; ++ch)
                mp3x_vbr_spectrum_demand(gfc, &gfc->l3_side.tt[gr][ch], retained[gr][ch], weights);
    }
    gfc->l3_side = saved_side;
    gfc->sv_qnt = saved_qnt;
    *gfc->ATH = saved_ath;
    gfc->ov_enc.bitrate_index = saved_index;
    gfc->ov_enc.padding = saved_padding;
    gfc->sv_enc.ResvSize = saved_resv;
    gfc->sv_enc.ResvMax = saved_max;
    gfc->mp3x_packet_size = saved_packet;
    if (gfc->pinfo) {
        gfc->pinfo->mean_bits = saved_pinfo_mean;
        gfc->pinfo->resvsize = saved_pinfo_resv;
    }
    return gfc->sv_enc.internal_error ? -1 : used_bits;
}
#endif


void
VBR_new_iteration_loop(lame_internal_flags * gfc, const LAME_FLOAT pe[2][2],
                       LAME_UNUSED const LAME_FLOAT ms_ener_ratio[2], const III_psy_ratio ratio[2][2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *const eov = &gfc->ov_enc;
    LAME_FLOAT   l3_xmin[2][2][SFBMAX];

    LAME_FLOAT   xrpow[2][2][SAMPLES_PER_GRANULE];
    int     frameBits[16];
    int     used_bits;
    int     max_bits[2][2];
    int     ch, gr, analog_silence, pad;
    III_side_info_t *const l3_side = &gfc->l3_side;

    const LAME_FLOAT (*const_l3_xmin)[2][SFBMAX] = (const LAME_FLOAT (*)[2][SFBMAX])l3_xmin;
    const LAME_FLOAT (*const_xrpow)[2][SAMPLES_PER_GRANULE] = (const LAME_FLOAT (*)[2][SAMPLES_PER_GRANULE])xrpow;
    const int (*const_max_bits)[2] = (const int (*)[2])max_bits;


    memset(xrpow, 0, sizeof(xrpow));

    analog_silence = VBR_new_prepare(gfc, pe, ratio, l3_xmin, frameBits, max_bits, &pad, 0);

    for (gr = 0; gr < cfg->mode_gr; gr++) {
        for (ch = 0; ch < cfg->channels_out; ch++) {
            gr_info *const cod_info = &l3_side->tt[gr][ch];

            /*  init_outer_loop sets up cod_info, scalefac and xrpow
             */
            if (0 == init_xrpow(gfc, cod_info, xrpow[gr][ch])) {
                max_bits[gr][ch] = 0; /* silent granule needs no bits */
            }
        }               /* for ch */
    }                   /* for gr */

    /*  quantize granules with lowest possible number of bits
     */

    used_bits = VBR_encode_frame(gfc, const_xrpow, const_l3_xmin, const_max_bits);


    if (!cfg->free_format) {
        int     i, j;

        /*  find lowest bitrate able to hold used bits
         */
        if (analog_silence && !cfg->enforce_min_bitrate) {
            /*  we detected analog silence and the user did not specify
             *  any hard framesize limit, so start with smallest possible frame
             */
            i = 1;
        }
        else {
            i = cfg->vbr_min_bitrate_index;
        }

        for (; i < cfg->vbr_max_bitrate_index; i++) {
            if (used_bits <= frameBits[i]) 
                break;
        }
        if (i > cfg->vbr_max_bitrate_index) {
            i = cfg->vbr_max_bitrate_index;
        }
        if (pad > 0) {
            for (j = cfg->vbr_max_bitrate_index; j > i; --j) {
                int const unused = frameBits[j] - used_bits;
                if (unused <= pad) 
                    break;
            }
            eov->bitrate_index = j;
        }
        else {
            eov->bitrate_index = i;
        }
    }
    else {
        eov->bitrate_index = 0;
    }
    if (used_bits <= frameBits[eov->bitrate_index]) {
        /* update Reservoire status */
        int     mean_bits;
#ifndef NDEBUG
        int const fullframebits = ResvFrameBegin(gfc, &mean_bits);
        assert(used_bits <= fullframebits);
#else
        ResvFrameBegin(gfc, &mean_bits);
#endif
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            for (ch = 0; ch < cfg->channels_out; ch++) {
                gr_info const *const cod_info = &l3_side->tt[gr][ch];
                ResvAdjust(gfc, cod_info);
            }
        }
        ResvFrameEnd(gfc, mean_bits);
    }
    else {
        /* SHOULD NOT HAPPEN INTERNAL ERROR
         */
        ERRORF(gfc, "INTERNAL ERROR IN VBR NEW CODE, please send bug report\n");
        gfc->sv_enc.internal_error = 1;
    }
}


/********************************************************************
 *
 *  calc_target_bits()
 *
 *  calculates target bits for ABR encoding
 *
 *  mt 2000/05/31
 *
 ********************************************************************/


static void
calc_target_bits(lame_internal_flags * gfc,
                 const LAME_FLOAT pe[2][2],
                 LAME_FLOAT const ms_ener_ratio[2],
                 int targ_bits_out[2][2], int *analog_silence_bits_out,
                 int *max_frame_bits_out)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *const eov = &gfc->ov_enc;
    III_side_info_t const *const l3_side = &gfc->l3_side;
    LAME_FLOAT   res_factor;
    int     gr, ch, totbits, mean_bits;
    int     framesize = SAMPLES_PER_GRANULE * cfg->mode_gr;
    int     max_frame_bits=0, analog_silence_bits=0, targ_bits[2][2]={0};

    eov->bitrate_index = cfg->vbr_max_bitrate_index;
    max_frame_bits = ResvFrameBegin(gfc, &mean_bits);

    eov->bitrate_index = 1;
    mean_bits = getframebits(gfc) - cfg->sideinfo_len * 8;
    analog_silence_bits = mean_bits / (cfg->mode_gr * cfg->channels_out);

    mean_bits = cfg->vbr_avg_bitrate_kbps * framesize * 1000;
    if (gfc->sv_qnt.substep_shaping & SUBSTEP_TRUNCATE)
        mean_bits *= 1.09;
    mean_bits /= cfg->samplerate_out;
    mean_bits -= cfg->sideinfo_len * 8;
    mean_bits /= (cfg->mode_gr * cfg->channels_out);

    /*
       res_factor is the percentage of the target bitrate that should
       be used on average.  the remaining bits are added to the
       bitreservoir and used for difficult to encode frames.

       Since we are tracking the average bitrate, we should adjust
       res_factor "on the fly", increasing it if the average bitrate
       is greater than the requested bitrate, and decreasing it
       otherwise.  Reasonable ranges are from .9 to 1.0

       Until we get the above suggestion working, we use the following
       tuning:
       compression ratio    res_factor
       5.5  (256kbps)         1.0      no need for bitreservoir
       11   (128kbps)         .93      7% held for reservoir

       with linear interpolation for other values.

     */
    res_factor = .93 + .07 * (11.0 - cfg->compression_ratio) / (11.0 - 5.5);
    if (res_factor < .90)
        res_factor = .90;
    if (res_factor > 1.00)
        res_factor = 1.00;
    if (reservoir_feedback_active(gfc))
        res_factor = reservoir_feedback_abr_factor(gfc, res_factor);


    for (gr = 0; gr < cfg->mode_gr; gr++) {
        int     sum = 0;
        for (ch = 0; ch < cfg->channels_out; ch++) {
            targ_bits[gr][ch] = res_factor * mean_bits;

            if (pe[gr][ch] > 700) {
                int     add_bits = bits_in_range((pe[gr][ch] - 700) / 1.4, 0, mean_bits * 3 / 2);

                gr_info const *const cod_info = &l3_side->tt[gr][ch];

                /* short blocks use a little extra, no matter what the pe */
                if (cod_info->granule.block_type == SHORT_TYPE) {
                    if (add_bits < mean_bits / 2)
                        add_bits = mean_bits / 2;
                }
                /* at most increase bits by 1.5*average */
                if (add_bits > mean_bits * 3 / 2)
                    add_bits = mean_bits * 3 / 2;
                else if (add_bits < 0)
                    add_bits = 0;

                targ_bits[gr][ch] += add_bits;
            }
            if (targ_bits[gr][ch] > MAX_BITS_PER_CHANNEL) {
                targ_bits[gr][ch] = MAX_BITS_PER_CHANNEL;
            }
            sum += targ_bits[gr][ch];
        }               /* for ch */
        if (sum > MAX_BITS_PER_GRANULE) {
            for (ch = 0; ch < cfg->channels_out; ++ch) {
                targ_bits[gr][ch] *= MAX_BITS_PER_GRANULE;
                targ_bits[gr][ch] /= sum;
            }
        }
    }                   /* for gr */

    if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR)
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            reduce_side(targ_bits[gr], ms_ener_ratio[gr], mean_bits * cfg->channels_out,
                        MAX_BITS_PER_GRANULE);
        }

    /*  sum target bits
     */
    totbits = 0;
    for (gr = 0; gr < cfg->mode_gr; gr++) {
        for (ch = 0; ch < cfg->channels_out; ch++) {
            if (targ_bits[gr][ch] > MAX_BITS_PER_CHANNEL)
                targ_bits[gr][ch] = MAX_BITS_PER_CHANNEL;
            totbits += targ_bits[gr][ch];
        }
    }

    /*  repartion target bits if needed
     */
    if (totbits > max_frame_bits && max_frame_bits > 0) {
        int const act_totbits = totbits;
        totbits = 0;
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            for (ch = 0; ch < cfg->channels_out; ch++) {
                targ_bits[gr][ch] *= max_frame_bits;
                targ_bits[gr][ch] /= act_totbits;
                totbits += targ_bits[gr][ch];
            }
        }
    }
    assert( totbits <= max_frame_bits );

    /*  set output arguments
     */
    for (gr = 0; gr < cfg->mode_gr; gr++) {
        for (ch = 0; ch < cfg->channels_out; ch++) {
            int const gr_ch_bits = targ_bits[gr][ch];
            targ_bits_out[gr][ch] = gr_ch_bits;
            if (analog_silence_bits > gr_ch_bits)
                analog_silence_bits = gr_ch_bits;
        }
    }
    *analog_silence_bits_out = analog_silence_bits;
    *max_frame_bits_out = max_frame_bits;
}


/********************************************************************
 *
 *  ABR_iteration_loop()
 *
 *  encode a frame with a disired average bitrate
 *
 *  mt 2000/05/31
 *
 ********************************************************************/

void
ABR_iteration_loop(lame_internal_flags * gfc, const LAME_FLOAT pe[2][2],
                   const LAME_FLOAT ms_ener_ratio[2], const III_psy_ratio ratio[2][2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *const eov = &gfc->ov_enc;
    LAME_FLOAT   l3_xmin[SFBMAX];
    LAME_FLOAT   xrpow[SAMPLES_PER_GRANULE];
    int     targ_bits[2][2];
    int     mean_bits, max_frame_bits;
    int     ch, gr, ath_over;
    int     analog_silence_bits;
    gr_info *cod_info;
    int const band_search_on = stereo_rate_scope(gfc);
    III_side_info_t *const l3_side = &gfc->l3_side;

#if LAME_ENABLE_MP3PRO
    if(gfc->mp3pro_stream) {
        if(mp3pro_abr_select_frame(gfc) < 0) {
            gfc->sv_enc.internal_error = 1;
            return;
        }
        CBR_iteration_loop(gfc, pe, ms_ener_ratio, ratio);
        return;
    }
#endif
    mean_bits = 0;

    if (reservoir_feedback_active(gfc) && eov->frame_number == 0)
        gfc->sv_enc.reservoir_feedback_abr_credit = 0;
    calc_target_bits(gfc, pe, ms_ener_ratio, targ_bits, &analog_silence_bits, &max_frame_bits);


    /*  encode granules
     */
    for (gr = 0; gr < cfg->mode_gr; gr++) {
        LAME_FLOAT band_search_xmin[2][SFBMAX];
        int band_search_valid[2] = {0, 0};
        int search_needed = 0;

        if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
            ms_convert(gfc, gr);
        }
        for (ch = 0; ch < cfg->channels_out; ch++) {
            cod_info = &l3_side->tt[gr][ch];
            set_masking_lower(gfc, cod_info, 0);


            /*  cod_info, scalefac and xrpow get initialized in init_outer_loop
             */
            init_outer_loop(gfc, cod_info);
            if (init_xrpow(gfc, cod_info, xrpow)) {
                /*  xr contains energy we will have to encode
                 *  calculate the masking abilities
                 *  find some good quantization in outer_loop
                 */
                ath_over = calc_xmin(gfc, &ratio[gr][ch], cod_info, l3_xmin);
                if (0 == ath_over) /* analog silence */
                    targ_bits[gr][ch] = analog_silence_bits;

                if (band_search_on)
                    upper_band_mask(gfc, cod_info, l3_xmin);
                if (outer_loop(gfc, cod_info, l3_xmin, xrpow, ch, targ_bits[gr][ch]) > -0.50)
                    search_needed = 1;
                if (band_search_on) {
                    memcpy(band_search_xmin[ch], l3_xmin, cod_info->granule.psymax * sizeof(LAME_FLOAT));
                    band_search_valid[ch] = 1;
                }
            }
            if (band_search_on)
                continue;
            iteration_finish_one(gfc, gr, ch);
            assert(cod_info->huffman.part2_3_length <= MAX_BITS_PER_CHANNEL);
            assert(cod_info->huffman.part2_3_length <= targ_bits[gr][ch]);
        }               /* ch */
        if (band_search_on) {
            if (search_needed)
                band_search_refine(gfc, gr, band_search_xmin, band_search_valid, targ_bits[gr], 0);
            for (ch = 0; ch < 2; ++ch) {
                iteration_finish_one(gfc, gr, ch);
                cod_info = &l3_side->tt[gr][ch];
                assert(cod_info->huffman.part2_3_length + cod_info->quant.part2_length
                       <= channel_bit_limit(gfc, targ_bits[gr], ch));
            }
        }
    }                   /* gr */


    /*  find a bitrate which can refill the resevoir to positive size.
     */
    for (eov->bitrate_index = cfg->vbr_min_bitrate_index;
         eov->bitrate_index <= cfg->vbr_max_bitrate_index; eov->bitrate_index++) {
        if (ResvFrameBegin(gfc, &mean_bits) >= 0)
            break;
    }
    assert(eov->bitrate_index <= cfg->vbr_max_bitrate_index);
    if (reservoir_feedback_active(gfc))
        reservoir_feedback_credit_update(gfc);

    ResvFrameEnd(gfc, mean_bits);
}


/************************************************************************
 *
 *      CBR_iteration_loop()
 *
 *  author/date??
 *
 *  encodes one frame of MP3 data with constant bitrate
 *
 ************************************************************************/

void
CBR_iteration_loop(lame_internal_flags * gfc, const LAME_FLOAT pe[2][2],
                   const LAME_FLOAT ms_ener_ratio[2], const III_psy_ratio ratio[2][2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    LAME_FLOAT   l3_xmin[SFBMAX];
    LAME_FLOAT   xrpow[SAMPLES_PER_GRANULE];
    int     targ_bits[2];
    int     mean_bits, max_bits;
    int     gr, ch;
    III_side_info_t *const l3_side = &gfc->l3_side;
    gr_info *cod_info;
    int lookahead_plan_bits = 0;
    int const lookahead_start = gfc->sv_enc.ResvSize;

    int const band_search_on = stereo_rate_scope(gfc);

    {
        int const capacity = ResvFrameBegin(gfc, &mean_bits);
        if (gfc->sv_enc.lookahead_count)
            lookahead_plan_bits = lookahead_plan(gfc, mean_bits, capacity);
    }

    /* quantize! */
    for (gr = 0; gr < cfg->mode_gr; gr++) {
        LAME_FLOAT band_search_xmin[2][SFBMAX];
        int band_search_valid[2] = {0, 0};
        int search_needed = 0;

        /*  calculate needed bits
         */
        max_bits = on_pe(gfc, pe, targ_bits, mean_bits, gr, gr);

        if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
            ms_convert(gfc, gr);
            reduce_side(targ_bits, ms_ener_ratio[gr], mean_bits, max_bits);
        }
        if (reservoir_feedback_active(gfc))
            reservoir_feedback_cbr_target(gfc, pe, gr, mean_bits, max_bits, targ_bits);
        if (lookahead_plan_bits > 0)
            lookahead_target(gfc, pe, gr, max_bits, lookahead_plan_bits, lookahead_start, targ_bits);


        for (ch = 0; ch < cfg->channels_out; ch++) {
            cod_info = &l3_side->tt[gr][ch];
            set_masking_lower(gfc, cod_info, 0);

            /*  init_outer_loop sets up cod_info, scalefac and xrpow
             */
            init_outer_loop(gfc, cod_info);
            if (init_xrpow(gfc, cod_info, xrpow)) {
                /*  xr contains energy we will have to encode
                 *  calculate the masking abilities
                 *  find some good quantization in outer_loop
                 */
                (void) calc_xmin(gfc, &ratio[gr][ch], cod_info, l3_xmin);
                if (band_search_on)
                    upper_band_mask(gfc, cod_info, l3_xmin);
                if (outer_loop(gfc, cod_info, l3_xmin, xrpow, ch, targ_bits[ch]) > -0.50)
                    search_needed = 1;
                if (band_search_on) {
                    memcpy(band_search_xmin[ch], l3_xmin, cod_info->granule.psymax * sizeof(LAME_FLOAT));
                    band_search_valid[ch] = 1;
                }
            }

            if (band_search_on)
                continue;
            iteration_finish_one(gfc, gr, ch);
            assert(cod_info->huffman.part2_3_length <= MAX_BITS_PER_CHANNEL);
            assert(cod_info->huffman.part2_3_length <= targ_bits[ch]);
        }               /* for ch */
        if (band_search_on) {
            if (search_needed)
                band_search_refine(gfc, gr, band_search_xmin, band_search_valid, targ_bits, mean_bits);
            for (ch = 0; ch < 2; ++ch) {
                iteration_finish_one(gfc, gr, ch);
                cod_info = &l3_side->tt[gr][ch];
                assert(cod_info->huffman.part2_3_length + cod_info->quant.part2_length
                       <= channel_bit_limit(gfc, targ_bits, ch));
            }
        }
    }                   /* for gr */


    ResvFrameEnd(gfc, mean_bits);
#if LAME_ENABLE_MP3X
    if (gfc->mp3x_enabled && cfg->vbr == vbr_abr)
        reservoir_feedback_credit_update(gfc);
#endif
}
