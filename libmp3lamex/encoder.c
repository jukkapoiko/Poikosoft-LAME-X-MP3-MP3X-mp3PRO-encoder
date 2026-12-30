/*
 *      LAME MP3 encoding engine
 *
 *      Copyright (c) 1999 Mark Taylor
 *      Copyright (c) 2000-2002 Takehiro Tominaga
 *      Copyright (c) 2000-2011 Robert Hegemann
 *      Copyright (c) 2001 Gabriel Bouvigne
 *      Copyright (c) 2001 John Dahlstrom
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 */

/* $Id$ */

/*
 LAME-X | LAME extended MP3 encoder 
 Modified by Jukka Poikolainen / Poikosoft / https://www.poikosoft.com
 Modifications Copyright(c) Jukka Poikolainen & Poikosoft
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif


#include "lame.h"
#include "machine.h"
#include "encoder.h"
#include "util.h"
#include "lame_global_flags.h"
#include "newmdct.h"
#include "psymodel.h"
#include "lame-analysis.h"
#include "bitstream.h"
#include "VbrTag.h"
#include "quantize.h"
#include "quantize_pvt.h"
#include "float64_quantize.h"
#include "tables.h"
#if LAME_ENABLE_MP3PRO
#include "mp3pro/mp3pro_encoder.h"
#endif




/*
 * auto-adjust of ATH, useful for low volume
 * Gabriel Bouvigne 3 feb 2001
 *
 * modifies some values in
 *   gfp->internal_flags->ATH
 *   (gfc->ATH)
 */
/**
 * \brief Scale the absolute threshold of hearing to the loudness of the
 *        granule.
 *
 * A listener turns a quiet passage up. So a threshold for one playback level
 * is wrong for quiet material: noise below the threshold at a normal level
 * becomes audible when the volume is turned up. This function lowers the
 * threshold when the granule gets quieter, by up to about 32 dB.
 *
 * It uses psycho_loudness_approx(), a power sum weighted by equal loudness,
 * shifted by a configurable sensitivity. With it, the caller can move the
 * range where the adjustment works.
 *
 * The response is asymmetric on purpose. A rise takes effect after the delay
 * of one frame, so that a loud passage is not encoded with a threshold that is
 * still low from the quiet passage before. A fall happens slowly, so that a
 * short dip does not move the threshold down and up again.
 *
 * Turning the adjustment off is a supported setting (lame_set_athaa_type()).
 * It is the only way to encode with a threshold that assumes no playback
 * level.
 */
static void
adjust_ATH(lame_internal_flags const *const gfc)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    LAME_FLOAT   gr2_max, max_pow;

    if (gfc->ATH->use_adjust == 0) {
        gfc->ATH->adjust_factor = 1.0; /* no adjustment */
        return;
    }

    /* jd - 2001 mar 12, 27, jun 30 */
    /* loudness based on equal loudness curve; */
    /* use granule with maximum combined loudness */
    max_pow = gfc->ov_psy.loudness_sq[0][0];
    gr2_max = gfc->ov_psy.loudness_sq[1][0];
    if (cfg->channels_out == 2) {
        max_pow += gfc->ov_psy.loudness_sq[0][1];
        gr2_max += gfc->ov_psy.loudness_sq[1][1];
    }
    else {
        max_pow += max_pow;
        gr2_max += gr2_max;
    }
    if (cfg->mode_gr == 2) {
        max_pow = Max(max_pow, gr2_max);
    }
    max_pow *= 0.5;     /* max_pow approaches 1.0 for full band noise */

    /* jd - 2001 mar 31, jun 30 */
    /* user tuning of ATH adjustment region */
    max_pow *= gfc->ATH->aa_sensitivity_p;

    /*  adjust ATH depending on range of maximum value
     */

    /* jd - 2001 feb27, mar12,20, jun30, jul22 */
    /* continuous curves based on approximation */
    /* to GB's original values. */
    /* For an increase in approximate loudness, */
    /* set ATH adjust to adjust_limit immediately */
    /* after a delay of one frame. */
    /* For a loudness decrease, reduce ATH adjust */
    /* towards adjust_limit gradually. */
    /* max_pow is a loudness squared or a power. */
    if (max_pow > 0.03125) { /* ((1 - 0.000625)/ 31.98) from curve below */
        if (gfc->ATH->adjust_factor >= 1.0) {
            gfc->ATH->adjust_factor = 1.0;
        }
        else {
            /* preceding frame has lower ATH adjust; */
            /* ascend only to the preceding adjust_limit */
            /* in case there is leading low volume */
            if (gfc->ATH->adjust_factor < gfc->ATH->adjust_limit) {
                gfc->ATH->adjust_factor = gfc->ATH->adjust_limit;
            }
        }
        gfc->ATH->adjust_limit = 1.0;
    }
    else {              /* adjustment curve */
        /* about 32 dB maximum adjust (0.000625) */
        LAME_FLOAT const adj_lim_new = 31.98 * max_pow + 0.000625;
        if (gfc->ATH->adjust_factor >= adj_lim_new) { /* descend gradually */
            gfc->ATH->adjust_factor *= adj_lim_new * 0.075 + 0.925;
            if (gfc->ATH->adjust_factor < adj_lim_new) { /* stop descent */
                gfc->ATH->adjust_factor = adj_lim_new;
            }
        }
        else {          /* ascend */
            if (gfc->ATH->adjust_limit >= adj_lim_new) {
                gfc->ATH->adjust_factor = adj_lim_new;
            }
            else {      /* preceding frame has lower ATH adjust; */
                /* ascend only to the preceding adjust_limit */
                if (gfc->ATH->adjust_factor < gfc->ATH->adjust_limit) {
                    gfc->ATH->adjust_factor = gfc->ATH->adjust_limit;
                }
            }
        }
        gfc->ATH->adjust_limit = adj_lim_new;
    }
}

/***********************************************************************
 *
 *  some simple statistics
 *
 *  bitrate index 0: free bitrate -> not allowed in VBR mode
 *  : bitrates, kbps depending on MPEG version
 *  bitrate index 15: forbidden
 *
 *  mode_ext:
 *  0:  LR
 *  1:  LR-i
 *  2:  MS
 *  3:  MS-i
 *
 ***********************************************************************/

static void
updateStats(lame_internal_flags * const gfc)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    EncResult_t *eov = &gfc->ov_enc;
    int     gr, ch;
    assert(0 <= eov->bitrate_index && eov->bitrate_index < 16);
    assert(0 <= eov->mode_ext && eov->mode_ext < 4);

    /* count bitrate indices */
    eov->bitrate_channelmode_hist[eov->bitrate_index][4]++;
    eov->bitrate_channelmode_hist[15][4]++;

    /* count 'em for every mode extension in case of 2 channel encoding */
    if (cfg->channels_out == 2) {
        eov->bitrate_channelmode_hist[eov->bitrate_index][eov->mode_ext]++;
        eov->bitrate_channelmode_hist[15][eov->mode_ext]++;
    }
    for (gr = 0; gr < cfg->mode_gr; ++gr) {
        for (ch = 0; ch < cfg->channels_out; ++ch) {
            int     bt = gfc->l3_side.tt[gr][ch].granule.block_type;
            if (gfc->l3_side.tt[gr][ch].granule.mixed_block_flag)
                bt = 4;
            eov->bitrate_blocktype_hist[eov->bitrate_index][bt]++;
            eov->bitrate_blocktype_hist[eov->bitrate_index][5]++;
            eov->bitrate_blocktype_hist[15][bt]++;
            eov->bitrate_blocktype_hist[15][5]++;
        }
    }
}






static void
lame_encode_frame_init(lame_internal_flags * gfc, const sample_t *const inbuf[2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;

    int     ch, gr;

    if (gfc->lame_encode_frame_init == 0) {
        sample_t primebuff0[SUBBAND_LOOKBACK + 1152 + SAMPLES_PER_GRANULE];
        sample_t primebuff1[SUBBAND_LOOKBACK + 1152 + SAMPLES_PER_GRANULE];
        int const framesize = SAMPLES_PER_GRANULE * cfg->mode_gr;
        /* prime the MDCT/polyphase filterbank with a short block */
        int     i, j;
        gfc->lame_encode_frame_init = 1;
        memset(primebuff0, 0, sizeof(primebuff0));
        memset(primebuff1, 0, sizeof(primebuff1));
        for (i = 0, j = 0; i < SUBBAND_LOOKBACK + SAMPLES_PER_GRANULE * (1 + cfg->mode_gr); ++i) {
            if (i < framesize) {
                primebuff0[i] = 0;
                if (cfg->channels_out == 2)
                    primebuff1[i] = 0;
            }
            else {
                primebuff0[i] = inbuf[0][j];
                if (cfg->channels_out == 2)
                    primebuff1[i] = inbuf[1][j];
                ++j;
            }
        }
        /* polyphase filtering / mdct */
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            for (ch = 0; ch < cfg->channels_out; ch++) {
                gfc->l3_side.tt[gr][ch].granule.block_type = SHORT_TYPE;
            }
        }
        mdct_sub48(gfc, primebuff0, primebuff1);

        /* check FFT will not use a negative starting offset */
#if SAMPLES_PER_GRANULE < FFTOFFSET
# error FFTOFFSET greater than SAMPLES_PER_GRANULE: FFT uses a negative offset
#endif
        /* check if we have enough data for FFT */
        assert(gfc->sv_enc.mf_size >= (BLKSIZE + framesize - FFTOFFSET));
        /* check if we have enough data for polyphase filterbank */
        assert(gfc->sv_enc.mf_size >= (512 + framesize - 32));
    }

}







/**
 * \internal
 * \brief Runs the psychoacoustic model over the granules of a frame.
 *
 * It also sets each granule's block type, and in joint stereo the share of
 * the side channel in the energy.
 *
 * \param gfc            the encoder.
 * \param inbuf          the input of the frame, per channel.
 * \param masking_LR     receives the masking of left and right.
 * \param masking_MS     receives the masking of mid and side.
 * \param pe             receives the perceptual entropy of left and right.
 * \param pe_MS          receives the perceptual entropy of mid and side.
 * \param ms_ener_ratio  receives the side channel's share of the energy,
 *                       in joint stereo only.
 */
static void
run_psymodel(lame_internal_flags * gfc, const sample_t *const inbuf[2],
             III_psy_ratio masking_LR[2][2], III_psy_ratio masking_MS[2][2],
             LAME_FLOAT pe[2][2], LAME_FLOAT pe_MS[2][2], LAME_FLOAT ms_ener_ratio[2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    LAME_FLOAT   tot_ener[2][4];
    const sample_t *bufp[2] = {0, 0}; /* address of beginning of left & right granule */
    int     blocktype[2];
    int     ch, gr;

    /* psy model has a 1 granule (576) delay that we must compensate for
     * (mt 6/99).
     */
    for (gr = 0; gr < cfg->mode_gr; gr++) {

        for (ch = 0; ch < cfg->channels_out; ch++) {
            bufp[ch] = &inbuf[ch][SAMPLES_PER_GRANULE + gr * SAMPLES_PER_GRANULE - FFTOFFSET];
        }
        L3psycho_anal_vbr(gfc, bufp, gr,
                          masking_LR, masking_MS,
                          pe[gr], pe_MS[gr], tot_ener[gr], blocktype);

        if (cfg->mode == JOINT_STEREO) {
            ms_ener_ratio[gr] = tot_ener[gr][2] + tot_ener[gr][3];
            if (ms_ener_ratio[gr] > 0)
                ms_ener_ratio[gr] = tot_ener[gr][3] / ms_ener_ratio[gr];
        }

        /* block type flags */
        for (ch = 0; ch < cfg->channels_out; ch++) {
            gr_info *const cod_info = &gfc->l3_side.tt[gr][ch];
            cod_info->granule.block_type = blocktype[ch];
            cod_info->granule.mixed_block_flag = 0;
        }
    }
}


/**
 * \internal
 * \brief Chooses between mid/side and left/right coding of a frame.
 *
 * \param gfc    the encoder, with the block types of the frame.
 * \param pe     the perceptual entropy of left and right.
 * \param pe_MS  the perceptual entropy of mid and side.
 * \return MPG_MD_MS_LR or MPG_MD_LR_LR.
 */
static int
choose_mode_ext(lame_internal_flags const *gfc, LAME_FLOAT pe[2][2], LAME_FLOAT pe_MS[2][2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int     mode_ext = MPG_MD_LR_LR;
    int     ch, gr;

    if (cfg->force_ms) {
        mode_ext = MPG_MD_MS_LR;
    }
    else if (cfg->mode == JOINT_STEREO) {
        LAME_FLOAT   sum_pe_MS = 0;
        LAME_FLOAT   sum_pe_LR = 0;
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            for (ch = 0; ch < cfg->channels_out; ch++) {
                sum_pe_MS += pe_MS[gr][ch];
                sum_pe_LR += pe[gr][ch];
            }
        }

        LAME_FLOAT ms_limit = 1.0;
        /* based on PE: M/S coding would not use much more bits than L/R */
        if (sum_pe_MS <= ms_limit * sum_pe_LR) {

            gr_info const *const gi0 = &gfc->l3_side.tt[0][0];
            gr_info const *const gi1 = &gfc->l3_side.tt[cfg->mode_gr - 1][0];

            if (gi0[0].granule.block_type == gi0[1].granule.block_type
                && gi1[0].granule.block_type == gi1[1].granule.block_type) {

                mode_ext = MPG_MD_MS_LR;
            }
        }
    }
    return mode_ext;
}


/**
 * \internal
 * \brief Gives the frame analyzer what the model found in the frame.
 *
 * \param gfc            the encoder, with the analyzer's record.
 * \param ms_ener_ratio  the side channel's share of the energy.
 * \param pe_use         the perceptual entropy of the chosen channel mode.
 */
static void
copy_analysis_input(lame_internal_flags * gfc, LAME_FLOAT const ms_ener_ratio[2], LAME_FLOAT pe_use[2][2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int     ch, gr;

    for (gr = 0; gr < cfg->mode_gr; gr++) {
        for (ch = 0; ch < cfg->channels_out; ch++) {
            gfc->pinfo->ms_ratio[gr] = 0;
            gfc->pinfo->ms_ener_ratio[gr] = ms_ener_ratio[gr];
            gfc->pinfo->blocktype[gr][ch] = gfc->l3_side.tt[gr][ch].granule.block_type;
            gfc->pinfo->pe[gr][ch] = pe_use[gr][ch];
            /* pinfo->xr is double but tt[].granule.xr is LAME_FLOAT: convert
               element-wise, a raw copy would reinterpret the bits */
            {
                int     i;
                for (i = 0; i < SAMPLES_PER_GRANULE; ++i)
                    gfc->pinfo->xr[gr][ch][i] = gfc->l3_side.tt[gr][ch].granule.xr[i];
            }
            /* in psymodel, LR and MS data was stored in pinfo.  
               switch to MS data: */
            if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
                gfc->pinfo->ers[gr][ch] = gfc->pinfo->ers[gr][ch + 2];
                memcpy(gfc->pinfo->energy[gr][ch], gfc->pinfo->energy[gr][ch + 2],
                       sizeof(gfc->pinfo->energy[gr][ch]));
            }
        }
    }
}


/**
 * \internal
 * \brief Smooths the perceptual entropy over the frames, for CBR and ABR.
 *
 * A low-pass filter runs over the sum of each frame's entropy, and the
 * entropy of this frame is scaled by the result.
 *
 * \param gfc     the encoder, with the history of the sums.
 * \param pe_use  the perceptual entropy of the frame; it is scaled in place.
 */
static void
smooth_pe(lame_internal_flags * gfc, LAME_FLOAT pe_use[2][2])
{
    static LAME_FLOAT const fircoef[9] = {
        -0.0207887 * 5, -0.0378413 * 5, -0.0432472 * 5, -0.031183 * 5,
        7.79609e-18 * 5, 0.0467745 * 5, 0.10091 * 5, 0.151365 * 5,
        0.187098 * 5
    };
    SessionConfig_t const *const cfg = &gfc->cfg;
    int     ch, gr, i;
    LAME_FLOAT   f;

    for (i = 0; i < 18; i++)
        gfc->sv_enc.pefirbuf[i] = gfc->sv_enc.pefirbuf[i + 1];

    f = 0.0;
    for (gr = 0; gr < cfg->mode_gr; gr++)
        for (ch = 0; ch < cfg->channels_out; ch++)
            f += pe_use[gr][ch];
    gfc->sv_enc.pefirbuf[18] = f;

    f = gfc->sv_enc.pefirbuf[9];
    for (i = 0; i < 9; i++)
        f += (gfc->sv_enc.pefirbuf[i] + gfc->sv_enc.pefirbuf[18 - i]) * fircoef[i];

    if (f > 0) {
        f = (670 * 5 * cfg->mode_gr * cfg->channels_out) / f;
        for (gr = 0; gr < cfg->mode_gr; gr++) {
            for (ch = 0; ch < cfg->channels_out; ch++) {
                pe_use[gr][ch] *= f;
            }
        }
    }
}


/**
 * \internal
 * \brief Gives the frame analyzer the frame's input samples and noise.
 *
 * \param gfc      the encoder, with the analyzer's record.
 * \param inbuf    the input of the frame, per channel.
 * \param masking  the masking of the chosen channel mode.
 */
static void
copy_analysis_output(lame_internal_flags * gfc, const sample_t *const inbuf[2],
                     const III_psy_ratio (*masking)[2])
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int const framesize = SAMPLES_PER_GRANULE * cfg->mode_gr;
    int     ch;

    for (ch = 0; ch < cfg->channels_out; ch++) {
        int     j;
        for (j = 0; j < FFTOFFSET; j++)
            gfc->pinfo->pcmdata[ch][j] = gfc->pinfo->pcmdata[ch][j + framesize];
        for (j = FFTOFFSET; j < 1600; j++) {
            gfc->pinfo->pcmdata[ch][j] = inbuf[ch][j - FFTOFFSET];
        }
    }
    gfc->sv_qnt.masking_lower = 1.0;

    set_frame_pinfo(gfc, masking);
}


/************************************************************************
*
* encodeframe()           Layer 3
*
* encode a single frame
*
************************************************************************
lame_encode_frame()


                       gr 0            gr 1
inbuf:           |--------------|--------------|--------------|


Polyphase (18 windows, each shifted 32)
gr 0:
window1          <----512---->
window18                 <----512---->

gr 1:
window1                         <----512---->
window18                                <----512---->



MDCT output:  |--------------|--------------|--------------|

FFT's                    <---------1024---------->
                                         <---------1024-------->



    inbuf = buffer of PCM data size=MP3 framesize
    encoder acts on inbuf[ch][0], but output is delayed by MDCTDELAY
    so the MDCT coefficints are from inbuf[ch][-MDCTDELAY]

    psy-model FFT has a 1 granule delay, so we feed it data for the 
    next granule.
    FFT is centered over granule:  224+576+224
    So FFT starts at:   576-224-MDCTDELAY

    MPEG2:  FFT ends at:  BLKSIZE+576-224-MDCTDELAY      (1328)
    MPEG1:  FFT ends at:  BLKSIZE+2*576-224-MDCTDELAY    (1904)

    MPEG2:  polyphase first window:  [0..511]
                      18th window:   [544..1055]          (1056)
    MPEG1:            36th window:   [1120..1631]         (1632)
            data needed:  512+framesize-32

    A close look newmdct.c shows that the polyphase filterbank
    only uses data from [0..510] for each window.  Perhaps because the window
    used by the filterbank is zero for the last point, so Takehiro's
    code doesn't bother to compute with it.

    FFT starts at 576-224-MDCTDELAY (304)  = 576-FFTOFFSET

*/

#if LAME_ENABLE_MP3X
/* MP3X native hybrid-domain SBR (MXJ wire format).
 * Measure the original alias-reduced spectra in the coded-channel domain,
 * and write a compact self-contained envelope before clearing highband bins.
 * The transport places each packet at the logical ancillary boundary. */
static double
mp3x_coefficient(const lame_internal_flags *gfc, int gr, int ch, int i)
{
    double x = gfc->l3_side.tt[gr][ch].granule.xr[i];
    if (gfc->cfg.channels_out == 2 && gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
        double l = gfc->l3_side.tt[gr][0].granule.xr[i];
        double r = gfc->l3_side.tt[gr][1].granule.xr[i];
        x = (ch ? l - r : l + r) * (SQRT2 * 0.5);
    }
    return x;
}

static int
mp3x_index(int short_block, int k, int w)
{
    return short_block ? 3 * k + w : k;
}

static double
mp3x_energy(const lame_internal_flags *gfc, int gr, int ch, int short_block,
            int w, int first, int last)
{
    double sum = 0;
    int k;
    for (k = first; k < last; ++k) {
        double x = mp3x_coefficient(gfc, gr, ch, mp3x_index(short_block, k, w));
        sum += x * x;
    }
    return sum;
}

/* Estimate the core coding pressure in bits/second from the physical budget,
 * with a conservative expected MP3X packet size.  This is deliberately one
 * smooth objective instead of separate thresholds for individual bitrates. */
static double
mp3x_core_budget(const lame_internal_flags *gfc)
{
    double kbps = bitrate_table[1][gfc->ov_enc.bitrate_index];
    double packet_bytes = gfc->cfg.channels_out == 2 ? 19.0 : 13.0;
    double cost = (packet_bytes + gfc->cfg.sideinfo_len) * 8.0 *
                  gfc->cfg.samplerate_out / (1152.0 * 1000.0);
    return Max(16.0, kbps - cost);
}

/* Ordered PE prefixes and unweighted masking terms. A partial band uses
 * its original prorated coefficient before multiplying the cached term. */
typedef struct {
    LAME_FLOAT prefix[SBMAX_l];
    double term[SBMAX_l][3];
    unsigned char active[SBMAX_l][3];
} mp3x_pe_cache;

/* Per-granule scratch, short-window data stored window-major. Only energy
 * prefixes starting at zero may be reused: subtraction would change rounding
 * for sums over other ranges. All storage belongs to this invocation. */
typedef struct {
    double power[2][576];
    double magnitude[2][576];
    double energy[2][579];
    double retained[2][579];
    double denom[2][576];
    mp3x_pe_cache pe[2];
    double target_pe, total, full_energy;
    double budget, pressure;
    int tolerance;
    int have_denom[2];
    int frame_bits;
} mp3x_cost_cache;

static const LAME_FLOAT mp3x_regcoef_s[] = {
    11.8, 13.6, 17.2, 32, 46.5, 51.3, 57.5, 67.1, 71.5, 84.6, 97.6, 130
};
static const LAME_FLOAT mp3x_regcoef_l[] = {
    6.8, 5.8, 5.8, 6.4, 6.5, 9.9, 12.1, 14.4, 15, 18.9, 21.6,
    26.9, 34.2, 40.2, 46.8, 56.5, 60.7, 73.9, 85.7, 93.4, 126.1
};

/** \internal Cache exact full-band PE sums and terms for partial bands.
 *  \param gfc Encoder state. \param mr Native masker.
 *  \param short_block Nonzero for short windows. \param cache Output cache.
 */
static void
mp3x_init_pe_cache(const lame_internal_flags *gfc, const III_psy_ratio *mr,
                   int short_block, mp3x_pe_cache *cache)
{
    const LAME_FLOAT *regcoef = short_block ? mp3x_regcoef_s : mp3x_regcoef_l;
    LAME_FLOAT pe = short_block ? 1236.28 / 4 : 1124.23 / 4;
    LAME_FLOAT masking_lower = gfc->sv_qnt.masking_lower;
    int limit = short_block ? SBMAX_s - 1 : SBMAX_l - 1;
    int windows = short_block ? 3 : 1;
    int sb, w;
    cache->prefix[0] = pe;
    for (sb = 0; sb < limit; ++sb) {
        for (w = 0; w < windows; ++w) {
            LAME_FLOAT thm = short_block ? mr->thm.s[sb][w] : mr->thm.l[sb];
            LAME_FLOAT en = short_block ? mr->en.s[sb][w] : mr->en.l[sb];
            cache->active[sb][w] = 0;
            if (thm > 0) {
                LAME_FLOAT x = thm * masking_lower;
                if (en > x) {
                    double term = en > x * 1e10 ? 10.0 * LOG10 : FAST_LOG10(en / x);
                    cache->active[sb][w] = 1;
                    cache->term[sb][w] = term;
                    /* Round every addition to native precision (also Float32). */
                    pe += regcoef[sb] * term;
                }
            }
        }
        cache->prefix[sb + 1] = pe;
    }
}

/** \internal Evaluate the native PE proxy at a candidate crossover.
 *  \param gfc Encoder state. \param short_block Nonzero for short windows.
 *  \param cutoff Cutoff in short-line units. \param cache Cached band terms.
 *  \return PE in native precision, using the original summation order.
 */
static LAME_FLOAT
mp3x_core_pe(const lame_internal_flags *gfc, int short_block, int cutoff,
             const mp3x_pe_cache *cache)
{
    const int *bands = short_block ? gfc->scalefac_band.s : gfc->scalefac_band.l;
    const LAME_FLOAT *regcoef = short_block ? mp3x_regcoef_s : mp3x_regcoef_l;
    int const limit = short_block ? SBMAX_s - 1 : SBMAX_l - 1;
    int const cut = short_block ? cutoff : 3 * cutoff;
    int sb = 0;
    while (sb < limit && bands[sb + 1] <= cut)
        ++sb;
    if (sb == limit || bands[sb] >= cut)
        return cache->prefix[sb];
    {
        LAME_FLOAT pe = cache->prefix[sb];
        LAME_FLOAT reg = regcoef[sb];
        int w, windows = short_block ? 3 : 1;
        reg *= (LAME_FLOAT)(cut - bands[sb]) / (bands[sb + 1] - bands[sb]);
        for (w = 0; w < windows; ++w) {
            if (cache->active[sb][w])
                pe += reg * cache->term[sb][w];
        }
        return pe;
    }
}

/** \internal Build the crossover-independent portion of the joint model.
 *  \param gfc Encoder state before any highband clearing.
 *  \param gr Granule.
 *  \param highest_cut Highest candidate in short-line units.
 *  \param masking Native masked spectral data.
 *  \param cache Output scratch for this granule's candidate search.
 */
static void
mp3x_init_cost_cache(const lame_internal_flags *gfc, int gr, int highest_cut,
                     const III_psy_ratio (*masking)[2], mp3x_cost_cache *cache)
{
    int ch;
    for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
        int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
        int const nw = short_block ? 3 : 1;
        int const n = short_block ? 192 : 576;
        int const hi = short_block ? highest_cut : 3 * highest_cut;
        int w, k;
        mp3x_init_pe_cache(gfc, &masking[gr][ch], short_block, &cache->pe[ch]);
        if (!cache->have_denom[short_block]) {
            for (k = 0; k < n; ++k) {
                double const f = (double)k / n;
                cache->denom[short_block][k] = 1.0 + 3.0 * f * f;
            }
            cache->have_denom[short_block] = 1;
        }
        for (w = 0; w < nw; ++w) {
            double *power = cache->power[ch] + w * n;
            double *mag = cache->magnitude[ch] + w * n;
            double *energy = cache->energy[ch] + w * (n + 1);
            double *retained = cache->retained[ch] + w * (n + 1);
            double x[576];
            double e, rms2;
            energy[0] = 0;
            for (k = 0; k < n; ++k) {
                x[k] = mp3x_coefficient(gfc, gr, ch, mp3x_index(short_block, k, w));
                power[k] = x[k] * x[k];
                mag[k] = fabs(x[k]);
                energy[k + 1] = energy[k] + power[k];
            }
            e = energy[n];
            rms2 = e / n;
            retained[0] = 0;
            if (!(e > 1e-30) || !isfinite(e))
                continue;
            for (k = 0; k < hi; ++k) {
                /* Preserve ordered multiplication: 10*x*x, not 10*(x*x). */
                retained[k + 1] = retained[k] + log1p(10.0 * x[k] * x[k] / (rms2 + 1e-30));
            }
        }
    }
}

/** \internal Build the source-domain cache for VBR carrier prediction.
 * The predictor does not use PE and sets coding pressure to zero.
 * Preserve the original ordered energy prefixes and exceptional-value
 * behavior; only finite retained-spectrum terms can be replaced by zero.
 * \param gfc Encoder state before any highband clearing.
 * \param gr Granule.
 * \param highest_cut Highest candidate in short-line units.
 * \param cache Output scratch for this granule's VBR rate search.
 */
static void
mp3x_init_vbr_cost_cache(const lame_internal_flags *gfc, int gr, int highest_cut,
                         mp3x_cost_cache *cache)
{
    int ch;
    for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
        int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
        int const nw = short_block ? 3 : 1;
        int const n = short_block ? 192 : 576;
        int const hi = short_block ? highest_cut : 3 * highest_cut;
        int w, k;
        if (!cache->have_denom[short_block]) {
            for (k = 0; k < n; ++k) {
                double const f = (double)k / n;
                cache->denom[short_block][k] = 1.0 + 3.0 * f * f;
            }
            cache->have_denom[short_block] = 1;
        }
        for (w = 0; w < nw; ++w) {
            double *power = cache->power[ch] + w * n;
            double *mag = cache->magnitude[ch] + w * n;
            double *energy = cache->energy[ch] + w * (n + 1);
            double *retained = cache->retained[ch] + w * (n + 1);
            double x[576];
            double e;
            energy[0] = 0;
            for (k = 0; k < n; ++k) {
                x[k] = mp3x_coefficient(gfc, gr, ch, mp3x_index(short_block, k, w));
                power[k] = x[k] * x[k];
                mag[k] = fabs(x[k]);
                energy[k + 1] = energy[k] + power[k];
            }
            e = energy[n];
            retained[0] = 0;
            if (!(e > 1e-30) || !isfinite(e))
                continue;
            /* With finite energy <= DBL_MAX / 16, 10*x*x cannot
             * overflow and the original log1p sum is finite. Since
             * pressure is +0.0, every retained term contributes +0.0.
             * Keep the original path for extreme finite inputs where
             * 10*x*x may overflow and 0*Inf must not become zero. */
            if (e <= DBL_MAX / 16.0) {
                memset(retained + 1, 0, hi * sizeof(*retained));
            }
            else {
                double const rms2 = e / n;
                for (k = 0; k < hi; ++k) {
                    retained[k + 1] = retained[k] + log1p(10.0 * x[k] * x[k] / (rms2 + 1e-30));
                }
            }
        }
    }
}

/** \internal Exact energy sum over a cached coded-domain range.
 *  \param cache Granule scratch.
 *  \param ch Coded channel.
 *  \param short_block Nonzero for short windows.
 *  \param w Window index.
 *  \param first First included line.
 *  \param last First excluded line.
 *  \return Sum of squared double coefficients in the original order.
 */
static double
mp3x_cached_energy(const mp3x_cost_cache *cache, int ch, int short_block,
                   int w, int first, int last)
{
    int const n = short_block ? 192 : 576;
    double const *power = cache->power[ch] + w * n;
    double sum = 0;
    int k;
    if (first == 0)
        return cache->energy[ch][w * (n + 1) + last];
    for (k = first; k < last; ++k)
        sum += power[k];
    return sum;
}

/* Source-domain rate/distortion proxy for a candidate crossover.  Evaluate
 * the actual upper-half replication geometry, the tonal concentration
 * difference in every target group, and the coding pressure of retained
 * coefficients.  Short-window mismatch has extra weight to preserve
 * transients.  Anchor the search softly to the normal lowpass rather than
 * allowing an unnecessary large highband merely because it saves bits. */
static double
mp3x_crossover_cost(const lame_internal_flags *gfc, int gr, int candidate,
                    int preferred, int limit, const mp3x_cost_cache *cache)
{
    double cost = 0.0;
    double const pressure = cache->pressure;
    int ch;
    for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
        int short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
        int n = short_block ? 192 : 576;
        int cut = short_block ? candidate : 3 * candidate;
        int nw = short_block ? 3 : 1, ng = short_block ? 2 : 4;
        int w, k, g;
        for (w = 0; w < nw; ++w) {
            double const *power = cache->power[ch] + w * n;
            double const *mag = cache->magnitude[ch] + w * n;
            double e = cache->energy[ch][w * (n + 1) + n];
            double retained, mismatch = 0.0, tonal = 0.0;
            if (!(e > 1e-30) || !isfinite(e))
                continue;
            retained = cache->retained[ch][w * (n + 1) + cut];
            for (g = 0; g < ng; ++g) {
                int a = cut + (n - cut) * g / ng;
                int b = cut + (n - cut) * (g + 1) / ng;
                int const base = cut / 2;
                int const first_src = base + (a - cut) % (cut - base);
                int src = first_src;
                double ep = 0.0, et = 0.0, pmax = 0.0, tmax = 0.0, scale;
                for (k = a; k < b; src = base) {
                    int const count = Min(b - k, cut - src);
                    int i;
                    for (i = 0; i < count; ++i) {
                        double p = power[src + i];
                        double t = power[k + i];
                        ep += p;
                        et += t;
                        pmax = Max(pmax, p);
                        tmax = Max(tmax, t);
                    }
                    k += count;
                }
                scale = sqrt(et / (ep + 1e-30));
                if (et > 1e-30) {
                    double tc = tmax / et;
                    double pc = ep > 1e-30 ? pmax / ep : 0.0;
                    tonal += fabs(tc - pc) * et;
                }
                src = first_src;
                for (k = a; k < b; src = base) {
                    int const count = Min(b - k, cut - src);
                    int i;
                    const double *denom = cache->denom[short_block] + k;
                    /* Preserve the original division and ordered sum. */
                    if (gfc->simd.mp3x_mismatch && count >= gfc->simd.mp3x_mismatch_min) {
                        mismatch = gfc->simd.mp3x_mismatch(mag + src, mag + k,
                                                           denom, count, scale, mismatch);
                    }
                    else {
                        for (i = 0; i < count; ++i) {
                            double d = mag[k + i] - mag[src + i] * scale;
                            mismatch += d * d / denom[i];
                        }
                    }
                    k += count;
                }
            }
            cost += ((short_block ? 1.35 : 1.0) * mismatch / e + 0.20 * tonal / e
                + pressure * retained / n + 0.012 * (n - cut) / n) / nw;
        }
    }
    {
        double below = (double)Max(0, preferred - candidate) / Max(1, preferred);
        double above = (double)Max(0, candidate - preferred) / Max(1, limit);
        cost += 0.040 * below * below + 0.018 * below +
                0.008 * above * above;
    }
    return cost;
}

/* Compute the mid/side energy ratio after highband clearing; maintain the
 * original interleaved MDCT summation order even for short blocks. */
static void
mp3x_update_ms_ratio(lame_internal_flags *gfc, LAME_FLOAT ms_ener_ratio[2])
{
    int gr;
    if (gfc->cfg.channels_out != 2 || gfc->ov_enc.mode_ext != MPG_MD_MS_LR)
        return;
    for (gr = 0; gr < 2; ++gr) {
        double mid = mp3x_energy(gfc, gr, 0, 0, 0, 0, 576);
        double side = mp3x_energy(gfc, gr, 1, 0, 0, 0, 576);
        if (mid + side > 1e-30 && isfinite(mid + side))
            ms_ener_ratio[gr] = (LAME_FLOAT)(side / (mid + side));
    }
}

static unsigned
mp3x_gain(double target, double reference)
{
    double db, ratio;
    int q;
    if (!(target > 0) || !(reference > 0))
        return 0;
    ratio = target / reference;
    if (!(ratio >= 1e-8))
        return 0;
    if (!isfinite(ratio) || ratio >= 20.0)
        return 63;
    db = 10.0 * log10(ratio);
    if (db >= 13.0)
        return 63;
    q = (int)floor((db + 80.0) / 1.5 + 0.5) + 1;
    return (unsigned)Max(1, Min(63, q));
}

static unsigned
mp3x_crc16(const uint8_t *p, int length)
{
    unsigned crc = 0xffff;
    int i, b;
    for (i = 0; i < length; ++i) {
        crc ^= (unsigned)p[i] << 8;
        for (b = 0; b < 8; ++b)
            crc = ((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0)) & 0xffff;
    }
    return crc;
}

/* MSB-first fields; the body is initially all zero. */
static void
mp3x_put_bits(uint8_t *body, int *bit, unsigned value, int width)
{
    int k;
    for (k = width - 1; k >= 0; --k) {
        body[*bit / 8] |= (uint8_t)(((value >> k) & 1u) << (7 - *bit % 8));
        ++*bit;
    }
}

/* Prefix-coded delta lengths. Codes are 0 (same), 10s (unit delta),
 * 110ds (delta 2 or 3), and 111 + six-bit absolute escape. */
static int
mp3x_delta_bits(int d)
{
    int a = abs(d);
    return a == 0 ? 1 : a == 1 ? 3 : a <= 3 ? 5 : 9;
}

static void
mp3x_put_gain(uint8_t *body, int *bit, int q, int *prev)
{
    int d = q - *prev;
    int a = abs(d);
    unsigned sign = d < 0 ? 1u : 0u;
    if (!a)
        mp3x_put_bits(body, bit, 0, 1);
    else if (a == 1)
        mp3x_put_bits(body, bit, 4u | sign, 3);
    else if (a <= 3)
        mp3x_put_bits(body, bit, 24u | ((unsigned)(a - 2) << 1) | sign, 5);
    else {
        mp3x_put_bits(body, bit, 7, 3);
        mp3x_put_bits(body, bit, (unsigned)q, 6);
    }
    *prev = q;
}

/* Choose the cheaper of fine and coarse envelopes where adjacent target
 * levels are already sufficiently similar.  Coarse coding uses exact
 * combined-band energy, not averaging dB codes.  Never merge an active
 * band with a silent one. Raw-vs-delta mode is chosen losslessly by cost. */
static void
mp3x_write_record(const lame_internal_flags *gfc, int gr, int ch, int cutoff,
                  uint8_t *body, int *bit, const mp3x_cost_cache *cache)
{
    int short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
    int n = short_block ? 192 : 576, nw = short_block ? 3 : 1;
    int cut = short_block ? cutoff : 3 * cutoff;
    int ng = short_block ? 2 : 4;
    int q[6], coarse_q[3], coarse = 1, packed = 0;
    int w, g, j, count, prev, coded_bits;
    /* A continuous 1–2-code spread threshold (1.5–3 dB) at realistic
     * payload budgets. More precision is kept as the total rate rises. */
    int const tolerance = cache->tolerance;
    for (w = 0; w < nw; ++w) {
        double reference = mp3x_cached_energy(cache, ch, short_block, w, 0, cut) / cut;
        for (g = 0; g < ng; ++g) {
            int a = cut + (n - cut) * g / ng;
            int b = cut + (n - cut) * (g + 1) / ng;
            double target = mp3x_cached_energy(cache, ch, short_block, w, a, b) / (b - a);
            q[w * ng + g] = (int)mp3x_gain(target, reference);
        }
        for (g = 0; g < ng / 2 && coarse; ++g) {
            int a = cut + (n - cut) * g / (ng / 2);
            int b = cut + (n - cut) * (g + 1) / (ng / 2);
            int qa = q[w * ng + 2 * g], qb = q[w * ng + 2 * g + 1];
            double target = mp3x_cached_energy(cache, ch, short_block, w, a, b) / (b - a);
            int qc = (int)mp3x_gain(target, reference);
            coarse_q[w * (ng / 2) + g] = qc;
            if ((qa == 0) != (qb == 0) || (qc == 0) != (qa == 0) ||
                abs(qa - qb) > tolerance || abs(qa - qc) > 1 || abs(qb - qc) > 1)
                coarse = 0;
        }
    }
    count = nw * ng;
    if (coarse) {
        count /= 2;
        for (j = 0; j < count; ++j)
            q[j] = coarse_q[j];
    }
    prev = 0;
    coded_bits = 0;
    for (j = 0; j < count; ++j) {
        coded_bits += mp3x_delta_bits(q[j] - prev);
        prev = q[j];
    }
    packed = coded_bits < 6 * count;
    /* The trial search consumes only the exact length of these fields. */
    if (body == NULL) {
        *bit += 2 + (packed ? coded_bits : 6 * count);
        return;
    }
    mp3x_put_bits(body, bit, (unsigned)coarse, 1);
    mp3x_put_bits(body, bit, (unsigned)packed, 1);
    prev = 0;
    for (j = 0; j < count; ++j) {
        if (packed)
            mp3x_put_gain(body, bit, q[j], &prev);
        else
            mp3x_put_bits(body, bit, (unsigned)q[j], 6);
    }
}

/*! Joint MP3X crossover objective. Estimate core and SBR distortion,
 *  actual envelope record cost and constrained SFB21 precision risk.
 *  Native-band energy beyond the continuously attainable target must
 *  not dominate the legacy term when the core cannot encode it well. */
static double
mp3x_joint_cost(lame_internal_flags *gfc, int gr, int candidate, int native,
            int top, int target, int center, int radius, double gate,
            const mp3x_cost_cache *cache)
{
    int ch, bit = gfc->cfg.channels_out == 2 ? 9 : 8;
    double core_pe = 0, target_pe = cache->target_pe, lost = 0, total = cache->total;
    double top_energy = 0, full_energy = cache->full_energy;
    double rd, usable, pressure, legacy, movement, deviation, risk;
    for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
        int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
        int const want = short_block ? target : 3 * target;
        int const cut = short_block ? candidate : 3 * candidate;
        int const sfb21 = short_block ? top : 3 * top;
        int const nw = short_block ? 3 : 1;
        int w;
        core_pe += mp3x_core_pe(gfc, short_block, candidate, &cache->pe[ch]);
        for (w = 0; w < nw; ++w) {
            if (cut < want)
                lost += mp3x_cached_energy(cache, ch, short_block, w, cut, want);
            if (cut > sfb21)
                top_energy += mp3x_cached_energy(cache, ch, short_block, w, sfb21, cut);
        }
        mp3x_write_record(gfc, gr, ch, candidate, NULL, &bit, cache);
    }
    /* Estimate available bits per granule after half the packet framing
     * and this granule's actual compact records. The selected full
     * packet size is reserved exactly by the existing reservoir path. */
    usable = Max(64.0, (cache->frame_bits - 8.0 * gfc->cfg.sideinfo_len) / 2.0
                        - 24.0 - bit);
    pressure = log1p(core_pe / usable);
    legacy = Max(0.0, target_pe - core_pe) / Max(1.0, target_pe);
    if (total > 1e-30 && isfinite(total) && isfinite(lost))
        legacy += 0.4 * sqrt(Max(0.0, lost / total));
    rd = mp3x_crossover_cost(gfc, gr, candidate, center, native, cache);
    movement = gfc->mp3x_previous_cut ?
        (double)abs(candidate - gfc->mp3x_previous_cut) / native : 0.0;
    deviation = (double)(candidate - center) / radius;
    /* The highest scalefactor region lacks an independent transmitted
     * scalefactor. Reserve bandwidth for extension rather than trusting
     * an underfunded core to code an increasingly wide SFB21 region.
     * This softly vanishes when useful capacity increases. */
    risk = 0.0;
    if (candidate > top && native > top) {
        double const span = (double)(candidate - top) / (native - top);
        double load = 0.0;
        if (full_energy > 1e-30 && isfinite(full_energy) && isfinite(top_energy))
            load = log1p(1000.0 * Max(0.0, top_energy / full_energy));
        risk = (1.0 - gate) * span * span * (0.16 + 0.04 * load);
    }
    return 0.65 * rd + legacy + 0.055 * pressure * pressure
        + 0.14 * bit / usable + 0.03 * movement + 0.075 * deviation * deviation + risk;
}

/*! Capacity-normalized continuous MP3X search. At constrained useful
 *  bits/sample/channel, anchor near the highest scalefactor region.
 *  As capacity increases, relax the attainable band toward native MP3
 *  lowpass; keep a nonzero local search radius at every bitrate. */
static int
mp3x_choose_cut(lame_internal_flags *gfc, int gr, int native, int top,
                  const III_psy_ratio (*masking)[2], mp3x_cost_cache *cache)
{
    double const budget = cache->budget * 2.0 / gfc->cfg.channels_out *
                          44100.0 / gfc->cfg.samplerate_out;
    double const gate = 1.0 / (1.0 + pow(170.0 / budget, 6.0));
    double const attainable = top + (native - top) * gate;
    double const reduction = 0.125 / (1.0 + pow(budget / 78.0, 10.0));
    int const target = Max(32, Min(native, (int)floor(attainable + 0.5)));
    int const center = Max(32, Min(native, (int)floor(attainable * (1.0 - reduction) + 0.5)));
    int const radius = Max(3, (int)floor(0.055 * center + 1.5));
    int lo = Max(32, center - radius), hi = Min(native, center + radius);
    int prev = gfc->mp3x_previous_cut;
    int best, cand, ch;
    double best_cost;
    if (prev) {
        lo = Min(hi, Max(lo, prev - 6));
        hi = Max(lo, Min(hi, prev + 6));
    }
    mp3x_init_cost_cache(gfc, gr, hi, masking, cache);
    cache->target_pe = cache->total = cache->full_energy = 0;
    /* These three sums are independent of candidate. Preserve the
     * per-channel and per-window order rather than reassociating sums. */
    for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
        int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
        int const want = short_block ? target : 3 * target;
        int const end = short_block ? native : 3 * native;
        int const nw = short_block ? 3 : 1;
        int w;
        cache->target_pe += mp3x_core_pe(gfc, short_block, target, &cache->pe[ch]);
        for (w = 0; w < nw; ++w) {
            cache->total += mp3x_cached_energy(cache, ch, short_block, w, 0, want);
            cache->full_energy += mp3x_cached_energy(cache, ch, short_block, w, 0, end);
        }
    }
    best = Max(lo, Min(hi, center));
    best_cost = mp3x_joint_cost(gfc, gr, best, native, top, target, center, radius, gate, cache);
    /* Include interval endpoints and the center, searching subband
     * half-steps rather than all short-line indices. */
    for (cand = lo; ; cand = Min(hi, cand + 3)) {
        if (cand != Max(lo, Min(hi, center))) {
            double const cost = mp3x_joint_cost(gfc, gr, cand, native, top, target,
                                              center, radius, gate, cache);
            if (cost < best_cost) {
                best = cand;
                best_cost = cost;
            }
        }
        if (cand == hi)
            break;
    }
    gfc->mp3x_previous_cut = best;
    return best;
}

/** \internal \brief Physical MPEG-1 frame capacity including side information.
 * \param cfg Session configuration; \param index MPEG-1 bitrate index;
 * \param pad Padding slot; \return Total frame length in bits. */
static int
mp3x_rate_framebits(const SessionConfig_t *cfg, int index, int pad)
{
    return 8 * (144000 * bitrate_table[1][index] / cfg->samplerate_out + pad);
}

/** \internal \brief Choose the smallest carrier satisfying a fixed native
 * VBR spectral demand estimate and a source-domain SBR reconstruction cost.
 * Predict the center of the adaptive search at each legal rate from the
 * unchanged source spectrum. Native symbol demand is measured once, so
 * reducing the rate never changes the reference quality target.
 * \param gfc Encoder; \param masking Psychoacoustic bands;
 * \param pe Perceptual entropy; \return Bitrate index or -1. */
static int
mp3x_vbr_rate(lame_internal_flags *gfc, const III_psy_ratio (*masking)[2],
              const LAME_FLOAT pe[2][2])
{
    SessionConfig_t const *cfg = &gfc->cfg;
    double retained[2][2][193];
    mp3x_cost_cache cache[2];
    int const fixed = cfg->vbr_min_bitrate_index == cfg->vbr_max_bitrate_index;
    int const demand = mp3x_vbr_demand(gfc, pe, masking, fixed ? NULL : retained);
    int const native = Max(32, Min(190, cfg->lowpassfreq > 0 ?
        cfg->lowpassfreq * 384 / cfg->samplerate_out : 191));
    int const saved_index = gfc->ov_enc.bitrate_index;
    int top[2], gr, ch, idx, prepared = 0;
    int record_cut[2] = { -1, -1 }, record_tol[2] = { 0, 0 };
    int record_bits[2] = { 0, 0 }, error_cut[2] = { -1, -1 };
    double cached_error[2] = { 0.0, 0.0 };
    if (demand < 0)
        return -1;
    if (fixed)
        return cfg->vbr_min_bitrate_index;
    for (gr = 0; gr < 2; ++gr) {
        top[gr] = native;
        for (ch = 0; ch < cfg->channels_out; ++ch) {
            int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
            top[gr] = Min(top[gr], short_block ? gfc->scalefac_band.s[12] :
                          gfc->scalefac_band.l[21] / 3);
        }
    }
    for (idx = cfg->vbr_min_bitrate_index; idx < cfg->vbr_max_bitrate_index; ++idx) {
        int prev = gfc->mp3x_previous_cut, packet_bits = 0;
        int cuts[2], tolerance;
        int const capacity = mp3x_rate_framebits(cfg, idx, 0);
        double budget, gate, reduction, useful = 0.0, sbr_risk = 0.0;
        double saved[2];
        gfc->ov_enc.bitrate_index = idx;
        budget = mp3x_core_budget(gfc);
        tolerance = Min(2, Max(1, (int)floor(1.0 + 56.0 / budget)));
        budget *= 2.0 / cfg->channels_out * 44100.0 / cfg->samplerate_out;
        gate = 1.0 / (1.0 + pow(170.0 / budget, 6.0));
        reduction = 0.125 / (1.0 + pow(budget / 78.0, 10.0));
        for (gr = 0; gr < 2; ++gr) {
            double const attainable = top[gr] + (native - top[gr]) * gate;
            int const center = Max(32, Min(native, (int)floor(attainable * (1.0 - reduction) + 0.5)));
            int const radius = Max(3, (int)floor(0.055 * center + 1.5));
            int lo = Max(32, center - radius), hi = Min(native, center + radius), cut;
            double saved_gr = 0.0;
            if (prev) {
                lo = Min(hi, Max(lo, prev - 6));
                hi = Max(lo, Min(hi, prev + 6));
            }
            cut = Max(lo, Min(hi, center));
            cuts[gr] = prev = cut;
            packet_bits += cfg->channels_out == 2 ? 9 : 8;
            for (ch = 0; ch < cfg->channels_out; ++ch) {
                useful += retained[gr][ch][cut];
                saved_gr += Max(0.0, retained[gr][ch][192] - retained[gr][ch][cut]);
            }
            saved[gr] = saved_gr;
        }
        /* An optimistic budget omits the nonnegative reconstruction risk
         * and the envelope records. If even this cannot fit, the exact
         * objective cannot accept this carrier. Keep strict comparison
         * (not a negated acceptance test) for nonfinite input. */
        if (capacity < useful + 8 * cfg->sideinfo_len + 8 * ((packet_bits + 7) / 8 + 6))
            continue;
        if (!prepared) {
            for (gr = 0; gr < 2; ++gr) {
                cache[gr].have_denom[0] = cache[gr].have_denom[1] = 0;
                cache[gr].pressure = 0.0; /* isolate the SBR reconstruction proxy */
                mp3x_init_vbr_cost_cache(gfc, gr, native, &cache[gr]);
            }
            prepared = 1;
        }
        for (gr = 0; gr < 2; ++gr) {
            int const cut = cuts[gr];
            /* The envelope length depends on the cut and coding tolerance,
             * not the carrier index. A repeated pair has the same length. */
            if (record_cut[gr] != cut || record_tol[gr] != tolerance) {
                int bits = 0;
                cache[gr].tolerance = tolerance;
                for (ch = 0; ch < cfg->channels_out; ++ch)
                    mp3x_write_record(gfc, gr, ch, cut, NULL, &bits, &cache[gr]);
                record_bits[gr] = bits;
                record_cut[gr] = cut;
                record_tol[gr] = tolerance;
            }
            packet_bits += record_bits[gr];
        }
        /* Recheck the lower bound with the exact record lengths before
         * any source-domain reconstruction cost is measured. */
        if (capacity < useful + 8 * cfg->sideinfo_len + 8 * ((packet_bits + 7) / 8 + 6))
            continue;
        for (gr = 0; gr < 2; ++gr) {
            int const cut = cuts[gr];
            /* The zero-pressure reconstruction proxy is solely a function
             * of the original spectrum and cut, independent of tolerance. */
            if (error_cut[gr] != cut) {
                cached_error[gr] = mp3x_crossover_cost(gfc, gr, cut, cut, native, &cache[gr]) /
                    cfg->channels_out;
                error_cut[gr] = cut;
            }
            /* Discount only the part of native demand that is plausibly
             * recoverable by the extension. Poorly matching spectral
             * structures lose the savings continuously, not by bitrate. */
            sbr_risk += saved[gr] * Min(1.0, sqrt(Max(0.0, cached_error[gr])));
        }
        if (capacity >= useful + sbr_risk +
            8 * cfg->sideinfo_len + 8 * ((packet_bits + 7) / 8 + 6))
            break;
    }
    gfc->ov_enc.bitrate_index = saved_index;
    return idx;
}

/** \internal \brief Choose a physical carrier rate before the MP3X crossover.
 * ABR spends physical-frame credit on complexity; VBR derives native
 * full-rate quantization demand from the caller's V-quality setting.
 * \param gfc Encoder; \param masking Psychoacoustic bands;
 * \param pe Perceptual entropy; \return 0 or an internal error. */
static int
mp3x_select_rate(lame_internal_flags *gfc, const III_psy_ratio (*masking)[2],
                 const LAME_FLOAT pe[2][2])
{
    SessionConfig_t const *cfg = &gfc->cfg;
    int index, best = cfg->vbr_min_bitrate_index, pad = 0;
    int const sr = cfg->samplerate_out;

    if (cfg->vbr == vbr_abr) {
        int64_t const nominal = (int64_t)cfg->vbr_avg_bitrate_kbps * 1152000;
        double complexity = 0.0, relative, wanted, best_distance = 1e30;
        int gr, ch, p;
        int lo = cfg->vbr_min_bitrate_index, hi = cfg->vbr_max_bitrate_index;
        /* No lower/higher frame can repay rate debt at a hard endpoint.
         * Collapse the feasible set, keeping the same byte-padding controller. */
        if (cfg->vbr_avg_bitrate_kbps == bitrate_table[1][lo])
            hi = lo;
        if (cfg->vbr_avg_bitrate_kbps == bitrate_table[1][hi])
            lo = hi;
        for (gr = 0; gr < cfg->mode_gr; ++gr)
            for (ch = 0; ch < cfg->channels_out; ++ch)
                complexity += Max(0.0, (double)pe[gr][ch]);
        complexity = Max(64.0, complexity);
        if (gfc->mp3x_abr_pe_mean <= 0.0)
            gfc->mp3x_abr_pe_mean = complexity;
        relative = complexity / gfc->mp3x_abr_pe_mean - 1.0;
        relative = lo == hi ? 0.0 : Max(-0.75, Min(0.75, relative));
        gfc->mp3x_abr_pe_mean = 0.95 * gfc->mp3x_abr_pe_mean + 0.05 * complexity;
        wanted = nominal * (1.0 + 0.35 * relative) + gfc->mp3x_abr_credit / 4.0;
        for (index = lo; index <= hi; ++index)
            for (p = 0; p <= 1; ++p) {
                double const distance = fabs((double)mp3x_rate_framebits(cfg, index, p) * sr - wanted);
                if (distance < best_distance) {
                    best_distance = distance;
                    best = index;
                    pad = p;
                }
            }
        gfc->mp3x_abr_credit += nominal - (int64_t)mp3x_rate_framebits(cfg, best, pad) * sr;
        gfc->mp3x_abr_credit = Max(-16 * nominal, Min(16 * nominal, gfc->mp3x_abr_credit));
    }
    else {
        best = mp3x_vbr_rate(gfc, masking, pe);
        if (best < 0)
            return LAME_INTERNALERROR;
        gfc->mp3x_vbr_slot_lag += 144000 * bitrate_table[1][best] % sr;
        if (gfc->mp3x_vbr_slot_lag >= sr) {
            gfc->mp3x_vbr_slot_lag -= sr;
            pad = 1;
        }
    }
    gfc->ov_enc.bitrate_index = best;
    gfc->ov_enc.padding = pad;
    return 0;
}

static void
mp3x_prepare_frame(lame_internal_flags *gfc, const III_psy_ratio (*masking)[2],
                    LAME_FLOAT pe_use[2][2])
{
    mp3x_cost_cache cache;
    int gr, ch, bit = 0;
    uint8_t *packet = gfc->mp3x_packet;
    uint8_t *body = packet + 4;
    cache.have_denom[0] = cache.have_denom[1] = 0;
    cache.budget = mp3x_core_budget(gfc);
    cache.pressure = 0.060 * pow(84.0 / cache.budget, 1.55);
    cache.tolerance = Min(2, Max(1, (int)floor(1.0 + 56.0 / cache.budget)));
    cache.frame_bits = getframebits(gfc);
    memset(packet, 0, sizeof(gfc->mp3x_packet));
    memcpy(packet, "MXJ", 3);
    for (gr = 0; gr < 2; ++gr) {
        int limit = 191, cutoff;
        int normal = gfc->cfg.lowpassfreq > 0 ?
                     Max(32, gfc->cfg.lowpassfreq * 384 / gfc->cfg.samplerate_out) : 191;
        int const native = Max(32, Min(190, normal));
        for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
            int short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
            int const cap = short_block ? gfc->scalefac_band.s[12] : gfc->scalefac_band.l[21] / 3;
            limit = Min(limit, cap);
        }
        cutoff = mp3x_choose_cut(gfc, gr, native, Min(native, limit), masking, &cache);
        if (gfc->cfg.channels_out == 2)
            mp3x_put_bits(body, &bit, 1, 1);  /* shared crossover */
        mp3x_put_bits(body, &bit, (unsigned)cutoff, 8);
        /* Capture all coded-channel gains before either LR channel is cleared. */
        for (ch = 0; ch < gfc->cfg.channels_out; ++ch)
            mp3x_write_record(gfc, gr, ch, cutoff, body, &bit, &cache);
        for (ch = 0; ch < gfc->cfg.channels_out; ++ch) {
            LAME_FLOAT *xr = gfc->l3_side.tt[gr][ch].granule.xr;
            int cut = 3 * cutoff;
            int short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
            pe_use[gr][ch] = mp3x_core_pe(gfc, short_block, cutoff, &cache.pe[ch]);
            gfc->mp3x_cut[gr][ch] = cutoff;
            memset(xr + cut, 0, (576 - cut) * sizeof(*xr));
        }
    }
    {
        int size = (bit + 7) / 8;
        unsigned crc;
        /* Preserve the locked MXJ wire discriminator, 2 in the high bits;
         * the low six bits store the body length. */
        packet[3] = (uint8_t)((2 << 6) | size);
        crc = mp3x_crc16(packet, size + 4);
        packet[size + 4] = (uint8_t)(crc >> 8);
        packet[size + 5] = (uint8_t)crc;
        gfc->mp3x_packet_size = size + 6;
    }
}

#endif
static int
finish_frame(lame_internal_flags *gfc, const sample_t *inbuf[2],
                  const III_psy_ratio (*masking)[2], LAME_FLOAT pe_use[2][2],
                  const LAME_FLOAT ms_ener_ratio[2], unsigned char *mp3buf,
                  int mp3buf_size, int presmoothed)
{
    SessionConfig_t const *const cfg = &gfc->cfg;
    int mp3count;
    /****************************************
    *   Stage 4: quantization loop          *
    ****************************************/

#if LAME_ENABLE_MP3PRO
    if (gfc->mp3pro_stream && mp3pro_stream_prepare_frame(gfc) < 0) {
        gfc->sv_enc.internal_error = 1;
        return LAME_INTERNALERROR;
    }
#endif
    if (!presmoothed && (cfg->vbr == vbr_off || cfg->vbr == vbr_abr
#if LAME_ENABLE_MP3X
                         || gfc->mp3x_enabled
#endif
                         ))
        smooth_pe(gfc, pe_use);
#if LAME_ENABLE_MP3X
    if (gfc->mp3x_enabled)
        CBR_iteration_loop(gfc, (const LAME_FLOAT (*)[2])pe_use, ms_ener_ratio, masking);
    else
#endif
    switch (cfg->vbr)
    {
    default:
    case vbr_off:
        CBR_iteration_loop(gfc, (const LAME_FLOAT (*)[2])pe_use, ms_ener_ratio, masking);
        break;
    case vbr_abr:
        ABR_iteration_loop(gfc, (const LAME_FLOAT (*)[2])pe_use, ms_ener_ratio, masking);
        break;
    case vbr_mtrh:
        VBR_new_iteration_loop(gfc, (const LAME_FLOAT (*)[2])pe_use, ms_ener_ratio, masking);
        break;
    }
    if (gfc->sv_enc.internal_error)
        return LAME_INTERNALERROR;



    /****************************************
    *   Stage 5: bitstream formatting       *
    ****************************************/




    /*  write the frame to the bitstream  */
    if (format_bitstream(gfc) != 0)
        return LAME_INTERNALERROR;

    /* copy mp3 bit buffer into array */
    mp3count = copy_buffer(gfc, mp3buf, mp3buf_size, 1);


    if (cfg->write_lame_tag) {
        AddVbrFrame(gfc);
    }

    if (cfg->analysis && gfc->pinfo != NULL && inbuf != NULL)
        copy_analysis_output(gfc, inbuf, masking);

    ++gfc->ov_enc.frame_number;

    updateStats(gfc);

    return mp3count;
}

/** \internal \brief Check stereo modes supported by the frame queue.
 * \param gfc Encoder instance; \return Nonzero if the queue can be used. */
static int
lookahead_eligible(lame_internal_flags const *gfc)
{
    SessionConfig_t const *cfg = &gfc->cfg;
    return (cfg->vbr == vbr_off || cfg->vbr == vbr_abr
#if LAME_ENABLE_MP3X
        || gfc->mp3x_enabled
#endif
        ) && cfg->channels_out == 2
        && !cfg->free_format && !cfg->disable_reservoir && !cfg->analysis && !gfc->pinfo
#if LAME_ENABLE_MP3PRO
        && !gfc->mp3pro_stream && !gfc->mp3pro_provider
#endif
        ;
}

/** \internal \brief Cheap mask contrast estimate using existing psycho bands.
 * \param gfc Encoder; \param r Selected LR/MS energy and thresholds.
 * \param short_block Nonzero for short windows.
 * \return Bounded width-weighted audible-band pressure. */
static double
mask_contrast(lame_internal_flags const *gfc, III_psy_ratio const *r, int short_block
#if LAME_ENABLE_MP3X
              , int cutoff
#endif
              )
{
    double sum = 0.0;
    int b, w;
    if (short_block) {
        for (b = 0; b < SBMAX_s; ++b) {
            int const width =
#if LAME_ENABLE_MP3X
                cutoff ? Max(0, Min(cutoff, gfc->scalefac_band.s[b+1]) -
                gfc->scalefac_band.s[b]) :
#endif
                gfc->scalefac_band.s[b+1] - gfc->scalefac_band.s[b];
            for (w = 0; w < 3; ++w) {
                double const e = r->en.s[b][w], t = r->thm.s[b][w];
                if (e > 1e-12 && t >= 0.0 && e > t)
                    sum += width * (e - t) / (e + 3.0*t);
            }
        }
    }
    else {
        for (b = 0; b < SBMAX_l; ++b) {
            int const width =
#if LAME_ENABLE_MP3X
                cutoff ? Max(0, Min(3 * cutoff, gfc->scalefac_band.l[b+1]) -
                gfc->scalefac_band.l[b]) :
#endif
                gfc->scalefac_band.l[b+1] - gfc->scalefac_band.l[b];
            double const e = r->en.l[b], t = r->thm.l[b];
            if (e > 1e-12 && t >= 0.0 && e > t)
                sum += width * (e - t) / (e + 3.0*t);
        }
    }
    return sum;
}

static int
lookahead_commit(lame_internal_flags *gfc, unsigned char *mp3buf, int mp3buf_size)
{
    EncStateVar_t *esv = &gfc->sv_enc;
    int const index = esv->lookahead_head;
    lookahead_frame *f = &esv->lookahead_queue[index];
    int const bytes = esv->lookahead_bytes[index];
    LAME_FLOAT const future_ath = gfc->ATH->adjust_factor;
    int gr, ch, rc;
    assert(esv->lookahead_count > 0 && esv->lookahead_pending >= bytes);
    gfc->ATH->adjust_factor = f->ath_adjust;
    gfc->ov_enc.padding = f->padding;
    gfc->ov_enc.mode_ext = f->mode_ext;
#if LAME_ENABLE_MP3X
    if (gfc->mp3x_enabled) {
        int const packet_size = esv->lookahead_mp3x_bytes[index];
        if (packet_size < 7 || packet_size > MP3X_MAX_PACKET_BYTES) {
            gfc->sv_enc.internal_error = 1;
            return LAME_INTERNALERROR;
        }
        gfc->ov_enc.bitrate_index = f->mp3x_bitrate_index;
        gfc->mp3x_packet_size = packet_size;
        memcpy(gfc->mp3x_packet, f->mp3x_packet, (size_t)packet_size);
    }
#endif
    for (gr = 0; gr < gfc->cfg.mode_gr; ++gr)
        for (ch = 0; ch < 2; ++ch)
            gfc->l3_side.tt[gr][ch].granule = f->granule[gr][ch];
    rc = finish_frame(gfc, NULL, (const III_psy_ratio (*)[2])f->masking,
                           f->pe, f->ms_ratio, mp3buf, mp3buf_size, 1);
    gfc->ATH->adjust_factor = future_ath;
    if (rc < 0)
        return rc;
    if ((gfc->cfg.vbr == vbr_off
#if LAME_ENABLE_MP3X
         || gfc->mp3x_enabled
#endif
         ) && getframebits(gfc) != 8 * bytes)
        return LAME_INTERNALERROR;
    esv->lookahead_pending -= bytes;
    esv->lookahead_head = (esv->lookahead_head + 1) % LOOKAHEAD_FRAMES;
    --esv->lookahead_count;
    return rc;
}

int
lookahead_drain(lame_internal_flags *gfc, unsigned char *mp3buf, int mp3buf_size)
{
    int total = 0;
    while (gfc->sv_enc.lookahead_count > 0) {
        int const remaining = mp3buf_size > 0 && total == mp3buf_size ? -1
            : mp3buf_size - total;
        int const rc = lookahead_commit(gfc, mp3buf + total, remaining);
        if (rc < 0)
            return rc;
        total += rc;
    }
    return total;
}


int
lame_encode_mp3_frame(       /* Output */
                         lame_internal_flags * gfc, /* Context */
                         sample_t const *inbuf_l, /* Input */
                         sample_t const *inbuf_r, /* Input */
                         unsigned char *mp3buf, /* Output */
                         int mp3buf_size)
{                       /* Output */
    SessionConfig_t const *const cfg = &gfc->cfg;
    III_psy_ratio masking_LR[2][2]; /*LR masking & energy */
    III_psy_ratio masking_MS[2][2]; /*MS masking & energy */
    const III_psy_ratio (*masking)[2]; /*pointer to selected maskings */
    const sample_t *inbuf[2];

    LAME_FLOAT   ms_ener_ratio[2] = { .5, .5 };
    LAME_FLOAT   pe[2][2] = { {0., 0.}, {0., 0.} }, pe_MS[2][2] = { {
    0., 0.}, {
    0., 0.}};
    LAME_FLOAT (*pe_use)[2];

    inbuf[0] = inbuf_l;
    inbuf[1] = inbuf_r;

    if (gfc->sv_enc.internal_error)
        return LAME_INTERNALERROR;

    if (gfc->lame_encode_frame_init == 0) {
        /*first run? */
        lame_encode_frame_init(gfc, inbuf);

    }


    /********************** padding *****************************/
    /* padding method as described in 
     * "MPEG-Layer3 / Bitstream Syntax and Decoding"
     * by Martin Sieler, Ralph Sperschneider
     *
     * note: there is no padding for the very first frame
     *
     * Robert Hegemann 2000-06-22
     */
    gfc->ov_enc.padding = FALSE;
    if ((gfc->sv_enc.slot_lag -= gfc->sv_enc.frac_SpF) < 0) {
        gfc->sv_enc.slot_lag += cfg->samplerate_out;
        gfc->ov_enc.padding = TRUE;
    }



    /****************************************
    *   Stage 1: psychoacoustic model       *
    ****************************************/

    run_psymodel(gfc, inbuf, masking_LR, masking_MS, pe, pe_MS, ms_ener_ratio);


    /* auto-adjust of ATH, useful for low volume */
    adjust_ATH(gfc);


    /****************************************
    *   Stage 2: MDCT                       *
    ****************************************/

    /* polyphase filtering / mdct */
    mdct_sub48(gfc, inbuf[0], inbuf[1]);


    /****************************************
    *   Stage 3: MS/LR decision             *
    ****************************************/

    /* Here will be selected MS or LR coding of the 2 stereo channels */
    gfc->ov_enc.mode_ext = choose_mode_ext(gfc, pe, pe_MS);

    /* bit and noise allocation */
    if (gfc->ov_enc.mode_ext == MPG_MD_MS_LR) {
        masking = (const III_psy_ratio (*)[2])masking_MS; /* use MS masking */
        pe_use = pe_MS;
    }
    else {
        masking = (const III_psy_ratio (*)[2])masking_LR; /* use LR masking */
        pe_use = pe;
    }


    /* copy data for MP3 frame analyzer */
    if (cfg->analysis && gfc->pinfo != NULL)
        copy_analysis_input(gfc, ms_ener_ratio, pe_use);

#if LAME_ENABLE_MP3X
    /* Capture the original full-band MDCT and packet exactly once per input
     * frame. Snapshot the already bandwidth-limited granules and their
     * packet together, before the queued frame may be overwritten. */
    if (gfc->mp3x_enabled) {
        if (cfg->vbr != vbr_off &&
            mp3x_select_rate(gfc, masking, (const LAME_FLOAT (*)[2])pe_use) < 0)
            return LAME_INTERNALERROR;
        mp3x_prepare_frame(gfc, masking, pe_use);
        mp3x_update_ms_ratio(gfc, ms_ener_ratio);
        if (gfc->mp3x_packet_size < 7 || gfc->mp3x_packet_size > MP3X_MAX_PACKET_BYTES) {
            gfc->sv_enc.internal_error = 1;
            return LAME_INTERNALERROR;
        }
    }

#endif
    if (lookahead_eligible(gfc)) {
        EncStateVar_t *esv = &gfc->sv_enc;
        int const index = (esv->lookahead_head + esv->lookahead_count) % LOOKAHEAD_FRAMES;
        lookahead_frame *f = &esv->lookahead_queue[index];
        int gr, ch, total = 0;
        double demand = 0.0;
        double raw = 0.0, pressure = 0.0;
        for (gr = 0; gr < cfg->mode_gr; ++gr)
                for (ch = 0; ch < 2; ++ch) {
                    int const short_block = gfc->l3_side.tt[gr][ch].granule.block_type == SHORT_TYPE;
                    raw += Max(0.0, (double)pe_use[gr][ch]) + (short_block ? 150.0 : 0.0);
                    pressure += mask_contrast(gfc, &masking[gr][ch], short_block
#if LAME_ENABLE_MP3X
                        , gfc->mp3x_enabled
                            ? gfc->mp3x_cut[gr][ch] : 0
#endif
                        );
                }
        smooth_pe(gfc, pe_use);
        assert(esv->lookahead_count < LOOKAHEAD_FRAMES);
        for (gr = 0; gr < cfg->mode_gr; ++gr) {
            for (ch = 0; ch < 2; ++ch) {
                f->granule[gr][ch] = gfc->l3_side.tt[gr][ch].granule;
                f->masking[gr][ch] = masking[gr][ch];
                f->pe[gr][ch] = pe_use[gr][ch];
                demand += Max(0.0, (double)pe_use[gr][ch]);
                if (f->granule[gr][ch].block_type == SHORT_TYPE)
                    demand += 150.0;
            }
        }
        esv->lookahead_demand[index] = Max(64.0, 0.55 * raw + 0.45 * demand + 0.35 * pressure);
        memcpy(f->ms_ratio, ms_ener_ratio, sizeof(f->ms_ratio));
        f->padding = gfc->ov_enc.padding;
        f->mode_ext = gfc->ov_enc.mode_ext;
        f->ath_adjust = gfc->ATH->adjust_factor;
#if LAME_ENABLE_MP3X
        if (gfc->mp3x_enabled) {
            int const packet_size = gfc->mp3x_packet_size;
            f->mp3x_bitrate_index = gfc->ov_enc.bitrate_index;
            esv->lookahead_mp3x_bytes[index] = packet_size;
            memcpy(f->mp3x_packet, gfc->mp3x_packet, (size_t)packet_size);
        }
#endif
        esv->lookahead_bytes[index] = (cfg->vbr == vbr_off
#if LAME_ENABLE_MP3X
            || gfc->mp3x_enabled
#endif
            ) ? getframebits(gfc) / 8 : 0;
        ++esv->lookahead_count;
        esv->lookahead_pending += esv->lookahead_bytes[index];
        while (esv->lookahead_count >= LOOKAHEAD_FRAMES || esv->lookahead_flushing) {
            int const remaining = mp3buf_size > 0 && total == mp3buf_size
                ? -1 : mp3buf_size - total;
            int const rc = lookahead_commit(gfc, mp3buf + total, remaining);
            if (rc < 0)
                return rc;
            total += rc;
            if (!esv->lookahead_count)
                break;
        }
        return total;
    }
    return finish_frame(gfc, inbuf, masking, pe_use, ms_ener_ratio, mp3buf, mp3buf_size, 0);
}
