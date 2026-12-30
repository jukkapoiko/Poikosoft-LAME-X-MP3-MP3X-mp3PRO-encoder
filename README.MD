# LAME-X 4.1.3 — LAME eXtended

**An enhanced MP3 encoder with integrated mp3PRO and MP3X support, refined audio quality and optimized signal processing.**

LAME-X is developed by Jukka Poikolainen at [Poikosoft](https://www.poikosoft.com), based on the official [LAME 4.1](https://lame.sourceforge.io/) MP3 encoder. It retains the established MPEG Layer III format and native LAME VBR quality scale while improving audio fidelity across the bitrate range, encoder efficiency and application integration.

## Highlights

- **Unified adaptive CBR/ABR quality:** one masking- and spectrum-aware stereo quantization search across the supported 8–320 kbps range, with a content-adaptive candidate search and exact Huffman validation.
- **Adaptive bit-reservoir planning:** up to 32 queued frames in ordinary stereo CBR/ABR, with a planning horizon determined by available reservoir capacity and signal demand. ABR uses smooth feedback to track the requested average bitrate.
- **Full-corpus measured audio quality:** 40 lossless samples across ten CBR, ABR and VBR bitrate targets, with ordinary MP3, MP3X legacy and MP3X enhanced decoding; see the quality comparison below.
- **Wider usable audio bandwidth:** improved automatic sample-rate and lowpass selection at low bitrates.
- **Unity-gain encoding:** no automatic input attenuation, normalization or limiting.
- **Peak-aware quantization:** fewer decoded samples above 0 dBFS in the equal-gain CBR and ABR tests (24.5% and 29.4% fewer, respectively), without automatic attenuation, normalization or limiting. VBR peak behavior remains content-dependent; see the measured comparison below.
- **Integrated mp3PRO:** SBR, mono, stereo and LC-Stereo; CBR, ABR and VBR use a common core/SBR crossover policy.
- **MP3X:** same-rate SBR, using a single joint adaptive core/extension optimizer for MPEG-1 CBR, ABR and VBR with 64–320 kbps carrier frames at 32, 44.1 or 48 kHz. Opt in with `--mp3x`. The VBR carrier selector improves demand estimation and fractional-quality continuity while using the same joint core/SBR optimizer. Exact per-frame cost caching and early rejection of infeasible frame sizes reduce redundant VBR work. See [MP3X](MP3X.md).
- **Optional extension builds:** mp3PRO and MP3X are independently compiled in by default. Edit [lame_config.h](include/lame_config.h) and clean-rebuild to exclude either feature; see [FEATURE-SWITCHES.md](FEATURE-SWITCHES.md).
- **Float32 and Float64:** selectable internal processing precision, with integer and floating-point PCM input.
- **Optimized SIMD:** automatic scalar, SSE2, AVX and AVX2/FMA3 dispatch. The MP3X crossover optimizer reuses candidate-independent masking and geometry calculations; the measured exact AVX residual kernel is also used on AVX2/FMA3 CPUs.
- **Independent encoder instances:** separate DSP state, buffers, lookup tables and dispatch profiles for concurrent encoding.
- **Gapless metadata:** complete Info/LAME tags even at low indexed CBR rates, and VBRI/VBRX metadata for mp3PRO.

## What has changed since official LAME 4.1?

### MP3 audio quality and rate control

| Area | LAME-X improvement |
|---|---|
| Quantization and noise optimization | Revised scalefactor search, quantizer refinement, noise evaluation and exact Huffman-region selection for CBR, ABR and VBR. |
| CBR | Shared 32-frame lookahead queue with an adaptive reservoir planning horizon, content-aware frame targets, exact legal bit-budget checks and cached stereo spectral-band candidates. |
| ABR | Shared lookahead and spectral-band optimization, with bounded causal feedback from physical audio-frame bitrate and reservoir credit to improve average-rate tracking. |
| Spectral preservation | Content-adaptive candidate search weighs permitted masking noise, band energy and tonality, spectral-envelope deficits and audible upper-band dropouts. Masked, envelope-stable bands avoid unnecessary search. |
| Low-bitrate quantization | Pseudo half-step shaping is disabled for ordinary indexed CBR and ABR at 128 kbps and below, while spectral-hole protection is retained. This policy does not apply to VBR or mp3PRO. |
| VBR | Direct native V5–V9 stereo psychoacoustic presets with refined masking, transient and ATH settings; peak-sensitive noise limits in the existing MPEG-1 stereo VBR quantizer; revised automatic bandwidth selection and the original fractional V0–V9.999 scale. |
| Encoding effort | A consolidated encoding-quality path in place of the old selectable effort hierarchy; VBR quality remains a separate control. |
| Signal level | Unity input gain (1.0) by default, with explicit gain still available. Quantization accounts for peak and spectral behavior; VBR adjusts the allowed quantization noise near full-scale input peaks. This is not a peak limiter. |
| Sample-rate conversion | Dedicated adaptive Kaiser polyphase SRC for ordinary MP3, with instance-owned state and integer phase progression. |

### Input gain and automatic attenuation

Official LAME 4.1 applies a bitrate-dependent input gain in its CBR and ABR presets to reduce clipping risk. LAME-X does not apply this automatic attenuation.

| Native preset | Official LAME gain | Attenuation | LAME-X gain |
|---|---:|---:|---:|
| CBR/ABR 8–160 kbps | 0.95 | −0.446 dB | 1.00 |
| CBR/ABR 192 kbps | 0.97 | −0.265 dB | 1.00 |
| CBR/ABR 224 kbps | 0.98 | −0.175 dB | 1.00 |
| CBR/ABR 256–320 kbps | 1.00 | 0 dB | 1.00 |
| VBR V0–V9 | 1.00 | 0 dB | 1.00 |

For intermediate ABR targets the nearest native bitrate preset determines the gain. The 0.95 factor reduces amplitude by 5%; it is not restored automatically during decoding. LAME-X preserves the original PCM level by default while retaining explicit user-controlled scaling. Neither unity gain nor the revised quantizer guarantees that decoded lossy peaks remain below full scale.

### Decoded peak overshoots (separate earlier peak test)

Four full-length stereo sources, one from each test category, were encoded at every CBR and ABR target and at twelve bitrate-matched VBR qualities. Peaks were measured on the full gapless floating-point decoded PCM before clipping. Official LAME was tested both at its native gain and, for CBR/ABR, with explicit scaling that exactly cancels its automatic attenuation. VBR is already unity gain. The source audio, sample-rate policies and physical output bitrates are those of the respective encoders; no peak normalization or limiter was used.

| Mode | Metric | Official LAME 4.1 (native gain) | Official LAME 4.1 (unity gain) | LAME-X (unity gain) |
|---|---|---:|---:|---:|
| CBR | Samples above 0 dBFS per million | 13.25 | 58.58 | **44.20** |
| CBR | Mean positive file peak (dBFS) | +0.827 | +1.092 | +0.904 |
| CBR | Files exceeding 0 dBFS | 29/72 | 32/72 | 34/72 |
| ABR | Samples above 0 dBFS per million | 13.28 | 63.88 | **45.12** |
| ABR | Mean positive file peak (dBFS) | +0.929 | +1.238 | +1.113 |
| ABR | Files exceeding 0 dBFS | 44/100 | 47/100 | 46/100 |
| VBR | Samples above 0 dBFS per million | 50.74 | 50.74 | 52.62 |
| VBR | Mean positive file peak (dBFS) | +1.073 | +1.073 | +1.118 |
| VBR | Files exceeding 0 dBFS | 23/48 | 23/48 | 24/48 |

At equal input gain, LAME-X reduces the frequency of above-full-scale decoded samples by **24.5% in CBR and 29.4% in ABR**. The mean positive file peak (averaged only over files exceeding 0 dBFS) also decreases by 0.189 dB and 0.125 dB, respectively. Official LAME's native attenuation produces fewer overshoots than unity-gain LAME-X. The matched-bitrate VBR test shows a 3.7% increase in above-full-scale samples, not a reduction. The larger 12-source primary comparison, without the extra equal-gain CBR/ABR controls, gives a broader native-policy check:

| Mode | Samples above 0 dBFS per million—official | Samples above 0 dBFS per million—LAME-X |
|---|---:|---:|
| CBR | 118.93 | 310.52 |
| ABR | 110.97 | 321.87 |
| VBR | 341.33 | 326.86 |

In this independently bitrate-matched VBR comparison, LAME-X has 4.2% fewer above-full-scale samples, in contrast to the smaller four-source subset. In both tests, official native CBR/ABR attenuation reduces overshoots compared with unity-gain LAME-X. Peak-aware noise control is not a guarantee against overshoots.

### Automatic sample rate and bandwidth

For ordinary MP3 CBR/ABR with stereo input and automatic settings:

| Target bitrate | Output from 44.1 kHz input | Output from 48 kHz input | Nominal lowpass |
|---:|---:|---:|---:|
| 56 kbps | 24,000 Hz | 24,000 Hz | 10,000 Hz |
| 64 kbps | 32,000 Hz | 32,000 Hz | 15,000 Hz |
| 80 kbps | 44,100 Hz | 44,100 Hz | 15,500 Hz |
| 96 kbps | 44,100 Hz | 48,000 Hz | 16,000 Hz |
| 112 kbps | 44,100 Hz | 48,000 Hz | 16,500 Hz |
| 128 kbps | 44,100 Hz | 48,000 Hz | 17,000 Hz |

CBR changes from 44.1 kHz at 80 kbps to 32 kHz at 64 kbps. ABR uses the nearest standard bitrate table entry: 72–87 kbps selects 44.1 kHz, 60–71 kbps selects 32 kHz, and 59 kbps selects 24 kHz. At 88 kbps and above, 48 kHz source audio can retain its original sample rate.

For ordinary VBR stereo with both sample rate and lowpass left automatic and 44.1 or 48 kHz source audio, V4 retains the original 17,500 Hz lowpass. Qualities greater than V4 through just below V8.195 use 44.1 kHz; V8.195 through V9.05 use 32 kHz. Both sides of the V8.195 transition use a nominal 15,750 Hz lowpass. At V9 the lowpass is 15,300 Hz. Lower qualities fall back to the original lower-rate selection logic. Explicit settings take precedence. Actual bitrate can step down at the sample-rate boundary and depends on content.

The requested native VBR quality directly selects its psychoacoustic preset; there is no rate-calibration table or quality remapping. The public fractional quality scale and metadata are preserved. For ordinary MPEG-1 stereo VBR, the existing scalefactor search tightens the permitted band noise as nearby PCM peaks approach full scale. M/S channels share their peak analysis. The quantizer respects the existing bit budget and does not change PCM gain. Mixed-block granules and mp3PRO retain their established quantization rules.

### Performance and library architecture

- **Optimized processing:** vectorized spectral-band candidate generation, energy and distortion estimation, transient peak detection, quantization, scalefactor and noise search, exact Huffman bit counting, FFT/filterbank, DSP kernels and streaming hot paths. Explicit FMA3 is used with AVX2 where measured quality supports it. Peak-sensitive VBR noise limits are calculated once per granule/channel and reused across the scalefactor bands, sharing analysis in M/S stereo.
- **Centralized SIMD dispatch:** CPU and OS feature detection with separate Float32/Float64 × CBR/ABR/VBR dispatch profiles and dedicated mp3PRO dispatch. Individual routines can use a lower SIMD tier where appropriate.
- **Internal precision:** `LAME_USE_FLOAT32=1` selects Float32; `LAME_USE_FLOAT32=0` selects Float64. mp3PRO retains its dedicated Float64 analysis DSP.
- **Independent sessions:** mutable encoder state, work buffers, generated tables, SIMD selection and history are instance-owned. Each concurrent session must use its own `lame_t`; no shared mutable caches or added synchronization are required.
- **Memory ownership:** per-instance allocation and error handling; closing an encoder releases pending flush data even when the caller has not drained it.
- **Library identity:** `libmp3lamex`, with encoder identification `LAMEX4.1`.

### Streaming and multistage finalization

For ordinary stereo indexed CBR/ABR and stereo MP3X CBR/ABR/VBR, the frame queue can hold more encoded data than the traditional 7,200-byte flush buffer. Call `lame_encode_flush()` repeatedly until it returns zero, writing every positive-length chunk. A negative return is an error. The same drain rule applies to `lame_encode_flush_nogap()` before starting a new supported ordinary MP3 segment. MP3X does not support the no-gap segment mode. The encoder owns the pending flush data and releases it on close.

```c
int bytes;
while ((bytes = lame_encode_flush(gfp, mp3_buffer, sizeof(mp3_buffer))) > 0) {
    /* Write exactly bytes bytes from mp3_buffer. */
}
if (bytes < 0) {
    /* Handle the error before closing the encoder. */
}
```

Write or update the Info/Xing/LAME metadata after the complete drain and before `lame_close()`. Each stream uses its own encoder instance. Ordinary VBR and native mp3PRO retain their established flush behavior.

### MP3 metadata and gapless playback

Ordinary MP3 retains the original Info/Xing/LAME metadata. At low indexed CBR rates, if a normal audio-rate frame is too small to hold the full Info/LAME tag, the leading metadata frame uses the smallest legal bitrate that fits it. The audio frame bitrate, quantization, LAME bitrate field and gapless delay/padding remain unchanged. Existing metadata frames that already fit and free-format frames retain their sizing rules.

The optional MP3X Info/Xing identification extension follows the complete standard
Info/Xing/LAME tag; it does not change the audio-frame syntax. See
[MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT).

### Command-line decoding

With the matching Poikosoft-mpg123-MP3-MP3X-mp3PRO-decoder header and library, `lame --decode` automatically recognizes native MP3X and mp3PRO on seekable input and writes gapless IEEE Float32 WAV (or Float32 raw with `-t`). Ordinary MP3 retains its original 16-bit PCM WAV output. Tagless MP3X is identified by probing a bounded initial packet prefix; the Info tag is identification metadata, not proof of actual enhancement. Builds with stock mpg123 retain ordinary MP3 decoding. The Windows decoder-capable projects require `HaveMpg123=true` and matching headers and library. Use `Mpg123LinkMode=DLL` (default) for DLL/DEF or `Mpg123LinkMode=Static` for native libmpg123.lib; see [Visual Studio instructions](vc_solution/README.vs.txt).

### Integrated mp3PRO encoding

- Optional API and command-line encoding support.
- Half-rate MPEG-2 Layer III core with spectral band replication (SBR), enhanced output at 32, 44.1 or 48 kHz.
- Mono, conventional stereo and LC-Stereo; LC-Stereo uses a mono core with stereo enhancement information.
- CBR, ABR and quality-based VBR; automatic LC-Stereo below 48 kbps where compatible.
- Dedicated SBR analysis, QMF, envelope/noise estimation, wave coding and half-rate transport.
- A common, stream-level MP3 core/SBR crossover for CBR, ABR and VBR. The input sample rate, channel profile and nominal carrier bitrate select the legal QMF geometry; the MP3 core lowpass follows the same crossover, and SBR uses the widest valid upper band.
- VBRI with Poikosoft's VBRX extension for exact original sample count when representable, encoder delay, padding and gapless playback with a compatible decoder.

Higher CBR profiles can use ordinary full-rate MPEG-1 MP3 instead of SBR. mp3PRO does not use a full-rate MP3 core; use MP3X for same-rate SBR. See [mp3PRO formats](POIKOSOFT-MP3PRO-FORMATS.MD) and [mp3PRO API](POIKOSOFT-MP3PRO-API.MD) for supported settings and integration.

## MP3 and MP3X audio quality — original ViSQOL

Final source-release benchmark, December 30, 2026. Comparison of unmodified official LAME 4.1, LAME-X 4.1.3 Release, and one MP3X file decoded both with an ordinary MP3 decoder and with Poikosoft-mpg123-MP3-MP3X-mp3PRO-decoder enhancement. No encoder or decoder processing changes were made to generate these tables.

### Corpus and bitrate matching

- Forty authorized lossless Hydrogenaudio samples (ten each from Problematic, Billboard, Classical and HA Various), prepared at 44.1 kHz stereo. Input PCM and exact 48 kHz scoring-reference hashes were verified against the previous 40-sample test. Full clips are encoded and gapless decoded; the first six seconds of each aligned file are scored.
- Ten physical audio-frame rate targets, 64–320 kbps. Total frame bitrate includes all MP3X extension bytes and audio-frame padding, excludes the Info/Xing metadata frame and file tags, and is measured from the MPEG frame byte count and MPEG sample duration. Rates are equal-weight clip means.
- CBR uses the requested legal MPEG bitrate. ABR searches integer native ABR requests; VBR searches native fractional quality values V0–V9.999. Selection is based **only** on actual bitrate, never on a ViSQOL score. No encoder bitrate calibration or quality remapping, forced sample rate, custom lowpass, or gain override is used. The finite rate search does not prove that no alternative setting can ever match.
- For ABR/VBR the matching tolerance is ±max(1 kbps, 2% of the target) per codec and clip. At a rate that cannot be matched in the searched unrestricted settings, legal public bitrate bounds are tried; the closest above-target native demand is preferred for VBR when available, otherwise the available below-target anchor. Fixed min/max bounds and strict minimum can be used if necessary. Those remain ABR/VBR quantization paths, but fixed carrier streams are **not** unrestricted variable-bitrate streams. The ABR and VBR tables below report the bounded-inclusive comparison. Matching is per clip across all three encoders and both MP3X decode modes. Unmatched cases are not assigned an interpolated score.
- Native gains, joint stereo, automatic bandwidth and sample rate, Float32 LAME-X AVX2/FMA3, GCC optimized builds. Ordinary MP3 and MP3X legacy use the same FFmpeg float decoder as the previous benchmark; enhanced MP3X uses the released native Float32 mpg123-Poikosoft decoder. Gapless PCM lengths, MXJ packet CRC/geometry, ancillary nonoverlap and native rendered/rejected packet counts are validated. Exact scoring PCM hash pairs may reuse a previous result; all changed scoring pairs are evaluated again.
- Original Google ViSQOL v3.3.3 audio model (32 bands, original trained SVR, 48 kHz). Both reference and decoded stereo PCM use an identical ratio-aware Kaiser beta-14 polyphase FIR (2 × 256 × max(up, down) + 1 taps) with 0.5 seconds of context, then arithmetic mono downmix. Staged JAX implementation with double-precision Gammatone analysis and parity-tested exact spectrogram memoization; no independent C++ executable parity claim. Scores are finite-corpus objective model predictions, not a listening test or a stereo-image metric.

Mean ViSQOL across the ten matched rate means (only complete 40/40 rows at every rate):

| Mode | LAME 4.1 | LAME-X MP3 | MP3X legacy | MP3X enhanced |
|---|---:|---:|---:|---:|
| CBR | 4.0600 | 4.1995 | 4.0889 | 4.4444 |
| ABR (bounded-inclusive) | 4.0652 | 4.1806 | 4.0828 | 4.4360 |
| VBR (bounded-inclusive) | 3.9057 | 4.1189 | 4.0668 | 4.4351 |

### Reading the tables

Every codec cell is **ViSQOL MOS-LQO / bandwidth indicator in kHz**. Higher MOS is better. For ordinary MP3, bandwidth is the mean configured polyphase-filter transition **start**, or the output Nyquist boundary when the lowpass filter is disabled. For MP3X legacy it is the mean signaled adaptive core/SBR crossover (mean per clip, then across clips). For enhanced MP3X it is the decoded sample-rate Nyquist boundary; this is the maximum reconstruction span, **not** a measured flat passband or guarantee of reconstructed high-frequency energy. These indicators describe the encoder/decoder bandwidth settings, not swept-frequency passband measurements. Actual cutoff and audible bandwidth are signal dependent.

### CBR

| kbps | Samples | Actual kbps (LAME / X / MP3X) | LAME 4.1 | LAME-X MP3 | MP3X legacy | MP3X enhanced |
|---:|---:|---|---:|---:|---:|---:|
| 64 | 40/40 | 64.00 / 64.00 / 64.00 | 2.9419 / 10.94 | 3.4612 / 15.10 | 3.1280 / 13.12 | 3.8043 / 22.05 |
| 80 | 40/40 | 80.00 / 80.00 / 80.00 | 3.5471 / 13.55 | 3.6224 / 15.12 | 3.4294 / 13.72 | 4.0573 / 22.05 |
| 96 | 40/40 | 96.00 / 96.00 / 96.00 | 3.8621 / 15.10 | 3.9270 / 15.83 | 3.7700 / 15.09 | 4.2890 / 22.05 |
| 112 | 40/40 | 112.00 / 112.00 / 112.00 | 3.9620 / 15.12 | 4.1284 / 16.54 | 4.0246 / 15.73 | 4.4707 / 22.05 |
| 128 | 40/40 | 128.00 / 128.00 / 128.00 | 4.1871 / 16.54 | 4.2082 / 16.54 | 4.1393 / 15.95 | 4.5650 / 22.05 |
| 160 | 40/40 | 160.00 / 160.00 / 160.00 | 4.2938 / 17.25 | 4.3465 / 17.25 | 4.2346 / 16.27 | 4.6220 / 22.05 |
| 192 | 40/40 | 192.00 / 192.00 / 192.00 | 4.3874 / 18.67 | 4.4868 / 18.67 | 4.3877 / 17.21 | 4.6454 / 22.05 |
| 224 | 40/40 | 224.00 / 224.00 / 224.00 | 4.4356 / 19.38 | 4.5638 / 19.38 | 4.5159 / 18.49 | 4.6245 / 22.05 |
| 256 | 40/40 | 256.00 / 256.00 / 256.00 | 4.4572 / 19.38 | 4.5912 / 19.38 | 4.5835 / 19.18 | 4.6605 / 22.05 |
| 320 | 40/40 | 320.00 / 320.00 / 320.00 | 4.5262 / 20.09 | 4.6598 / 20.09 | 4.6765 / 20.33 | 4.7053 / 22.05 |
| **Average** | **40/rate** | — | **4.0600** | **4.1995** | **4.0889** | **4.4444** |

### ABR

| kbps | Samples | Actual kbps (LAME / X / MP3X) | LAME 4.1 | LAME-X MP3 | MP3X legacy | MP3X enhanced |
|---:|---:|---|---:|---:|---:|---:|
| 64 | 40/40 | 64.07 / 63.96 / 64.00 | 2.9224 / 10.86 | 3.4270 / 15.10 | 3.1174 / 13.12 | 3.7919 / 22.05 |
| 80 | 40/40 | 79.90 / 79.96 / 80.01 | 3.5350 / 13.46 | 3.6048 / 15.13 | 3.4307 / 13.77 | 4.0400 / 22.05 |
| 96 | 40/40 | 95.81 / 95.91 / 96.00 | 3.8651 / 15.06 | 3.8807 / 15.84 | 3.7622 / 15.07 | 4.2805 / 22.05 |
| 112 | 40/40 | 112.21 / 111.82 / 111.99 | 3.9946 / 15.56 | 4.0852 / 16.54 | 4.0048 / 15.70 | 4.4537 / 22.05 |
| 128 | 40/40 | 127.28 / 127.89 / 127.99 | 4.1930 / 16.56 | 4.1845 / 16.56 | 4.1269 / 15.94 | 4.5509 / 22.05 |
| 160 | 40/40 | 160.29 / 159.90 / 160.00 | 4.3180 / 17.71 | 4.3460 / 17.28 | 4.2359 / 16.27 | 4.6197 / 22.05 |
| 192 | 40/40 | 192.08 / 191.93 / 191.99 | 4.3959 / 18.99 | 4.4750 / 18.69 | 4.3863 / 17.19 | 4.6406 / 22.05 |
| 224 | 40/40 | 224.25 / 223.86 / 223.97 | 4.4402 / 19.38 | 4.5559 / 19.37 | 4.5086 / 18.42 | 4.6219 / 22.05 |
| 256 | 40/40 | 255.92 / 255.84 / 255.97 | 4.4747 / 19.81 | 4.5883 / 19.40 | 4.5803 / 19.15 | 4.6568 / 22.05 |
| 320 | 40/40 | 319.72 / 318.27 / 320.00 | 4.5131 / 20.09 | 4.6591 / 20.09 | 4.6749 / 20.33 | 4.7038 / 22.05 |
| **Average** | **40/rate** | — | **4.0652** | **4.1806** | **4.0828** | **4.4360** |

### VBR

| kbps | Samples | Actual kbps (LAME / X / MP3X) | LAME 4.1 | LAME-X MP3 | MP3X legacy | MP3X enhanced |
|---:|---:|---|---:|---:|---:|---:|
| 64 | 40/40 | 63.81 / 63.80 / 64.10 | 2.2821 / 9.07 | 3.0048 / 12.65 | 3.1752 / 13.12 | 3.8625 / 22.05 |
| 80 | 40/40 | 80.49 / 79.90 / 79.38 | 2.8837 / 11.32 | 3.7669 / 15.25 | 3.5945 / 14.14 | 4.1065 / 22.05 |
| 96 | 40/40 | 95.98 / 95.93 / 95.54 | 3.6507 / 14.87 | 3.9271 / 15.58 | 3.8221 / 14.70 | 4.3437 / 22.05 |
| 112 | 40/40 | 112.30 / 112.29 / 111.53 | 3.8831 / 15.72 | 4.0637 / 16.15 | 3.9637 / 15.25 | 4.4572 / 22.05 |
| 128 | 40/40 | 127.91 / 128.29 / 127.88 | 4.0751 / 16.50 | 4.1508 / 16.57 | 4.0782 / 15.66 | 4.5256 / 22.05 |
| 160 | 40/40 | 159.84 / 160.33 / 160.92 | 4.2535 / 17.36 | 4.2644 / 17.32 | 4.2150 / 16.18 | 4.6055 / 22.05 |
| 192 | 40/40 | 192.29 / 192.83 / 192.61 | 4.4002 / 18.35 | 4.3942 / 18.24 | 4.2975 / 16.73 | 4.6283 / 22.05 |
| 224 | 40/40 | 223.97 / 223.19 / 224.32 | 4.4764 / 19.70 | 4.4665 / 19.56 | 4.4126 / 17.79 | 4.6141 / 22.05 |
| 256 | 40/40 | 257.04 / 256.66 / 255.31 | 4.5506 / 21.45 | 4.5470 / 21.11 | 4.4972 / 19.45 | 4.5939 / 22.05 |
| 320 | 40/40 | 319.72 / 319.72 / 319.85 | 4.6016 / 22.05 | 4.6033 / 22.05 | 4.6120 / 21.59 | 4.6137 / 22.05 |
| **Average** | **40/rate** | — | **3.9057** | **4.1189** | **4.0668** | **4.4351** |

### Native output sample rates (kHz) — matched sets

All MP3X streams use 44.1 kHz; ordinary MP3 encoders select their own native sample rate. Each cell lists the observed minimum–maximum sample rate for LAME 4.1 / LAME-X (a single rate when constant). ABR and VBR include the explicitly labeled bitrate-bounded cases.

| kbps | CBR: LAME / X | ABR: LAME / X | VBR: LAME / X |
|---:|---|---|---|
| 64 | 24 / 32 | 24–32 / 32–44.1 | 12–44.1 / 12–44.1 |
| 80 | 32 / 44.1 | 24–32 / 44.1 | 16–44.1 / 16–44.1 |
| 96 | 32 / 44.1 | 32–44.1 / 44.1 | 16–44.1 / 16–44.1 |
| 112 | 44.1 / 44.1 | 32–44.1 / 44.1 | 16–44.1 / 16–44.1 |
| 128 | 44.1 / 44.1 | 44.1 / 44.1 | 22.05–44.1 / 32–44.1 |
| 160 | 44.1 / 44.1 | 44.1 / 44.1 | 32–44.1 / 44.1 |
| 192 | 44.1 / 44.1 | 44.1 / 44.1 | 44.1 / 44.1 |
| 224 | 44.1 / 44.1 | 44.1 / 44.1 | 44.1 / 44.1 |
| 256 | 44.1 / 44.1 | 44.1 / 44.1 | 44.1 / 44.1 |
| 320 | 44.1 / 44.1 | 44.1 / 44.1 | 44.1 / 44.1 |

## Building

### Linux / GCC

Both optional encoders are compiled in by default. Edit
`include/lame_config.h` to compile either extension out independently; see
[FEATURE-SWITCHES.md](FEATURE-SWITCHES.md). Use a clean build for each setting.

For an encoder-only build with both shared and static libraries, use separate
build directories from the source root:

```sh
mkdir build-f32 build-f64
(cd build-f32 && sh ../configure --disable-decoder --enable-shared --enable-static CFLAGS="-O2 -fno-fast-math -ffp-contract=off -DLAME_USE_FLOAT32=1" && make -j4)
(cd build-f64 && sh ../configure --disable-decoder --enable-shared --enable-static CFLAGS="-O2 -fno-fast-math -ffp-contract=off -DLAME_USE_FLOAT32=0" && make -j4)
```

The command-line program is built under `frontend/` and the static and
shared libraries under `libmp3lamex/.libs/` in each build directory.
`make install` installs the configured variant; choose separate installation
prefixes if installing both. `make dist` creates a complete source tarball.
For optional dependencies, installation and upstream unit tests, see the
original `INSTALL`, `INSTALL.configure` and `HACKING` files.

### Windows / Visual Studio

Open `vc_solution/vs_lame_encoder.slnx` for the encoder project set.
It contains the CLI, native static/shared library, Blade encoder DLL, and
internal encoder-only static library. Float32 is the default; set
`LameUseFloat32=0` for Float64. Enable `HaveMpg123=true` with the matching
Poikosoft-mpg123-MP3-MP3X-mp3PRO-decoder headers and decoder library to build a decoder-enabled frontend.
Use `Mpg123LinkMode=DLL` for DLL/DEF or `Mpg123LinkMode=Static` for libmpg123.lib.
See [README.vs.txt](vc_solution/README.vs.txt) for the Visual Studio
requirements and MSBuild commands. Native Windows build verification is
separate from the Linux tests.

## Documentation

| Document | Description |
|---|---|
| [MP3X.md](MP3X.md) | MP3X CBR/ABR/VBR, native sample rates and common optimizer |
| [POIKOSOFT-MP3X-API.MD](POIKOSOFT-MP3X-API.MD) | MP3X C API and integration examples |
| [LAME-API-CHANGES.MD](LAME-API-CHANGES.MD) | Application guidance for the extended LAME API and lifecycle |
| [MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT) | MP3X Info/Xing identification extension |
| [FEATURE-SWITCHES.md](FEATURE-SWITCHES.md) | Independent compile-time codec switches |
| [POIKOSOFT-MP3PRO-FORMATS.MD](POIKOSOFT-MP3PRO-FORMATS.MD) | Supported mp3PRO sample rates, bitrates and modes |
| [POIKOSOFT-MP3PRO-API.MD](POIKOSOFT-MP3PRO-API.MD) | mp3PRO C API and integration examples |
| [POIKOSOFT-MP3PRO-QUALITY.MD](POIKOSOFT-MP3PRO-QUALITY.MD) | mp3PRO quality comparison with Nero, xHE-AAC and Opus |

## Credits and licensing

LAME-X is based on LAME 4.1, with full acknowledgment to the original LAME developers and the [LAME Project](https://lame.sourceforge.io/).

LAME-X extensions and improvements: **Jukka Poikolainen / Poikosoft** — https://www.poikosoft.com.

The original LAME license and applicable third-party notices are retained in the source package. See [COPYING](COPYING) and [LICENSE](LICENSE).

---

**LAME eXtended 4.1.3 · Poikosoft**
