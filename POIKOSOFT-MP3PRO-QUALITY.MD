# LAME-X mp3PRO — audio quality comparison

**LAME-X mp3PRO, Nero mp3PRO, Fraunhofer xHE-AAC and Opus**

Full-sample objective audio-quality evaluation at 48, 64 and 96 kbps using the current production LAME-X v4.1.3 native mp3PRO encoder, compared with the measured competitor encodings on the **same 40 full-source intervals**.

## Results | original full-band ViSQOL

ViSQOL audio MOS-LQO: higher is better. Bold indicates the highest numerical mean in a row, not a statistically established perceptual advantage.

| Nominal kbps | Samples | LAME-X mp3PRO | Nero mp3PRO | xHE-AAC | Opus |
|---:|---:|---:|---:|---:|---:|
| 48 | 40 | **4.254** | 3.951 | 4.185 | 4.090 |
| 64 | 40 | 4.337 | 3.999 | **4.429** | 4.154 |
| 96 | 40 | 4.482 | 4.351 | **4.511** | 4.351 |

### LAME-X score differences

Positive values favor current LAME-X. Differences are calculated from unrounded paired means; each comparator value is from the prior test on the identical measurement reference.

| Nominal kbps | LAME-X minus Nero | LAME-X minus xHE-AAC | LAME-X minus Opus |
|---:|---:|---:|---:|
| 48 | +0.303 | +0.069 | +0.164 |
| 64 | +0.338 | -0.092 | +0.184 |
| 96 | +0.131 | -0.030 | +0.131 |

### Actual achieved bitrates

Mean effective audio payload bitrate in kbps, excluding container and leading metadata overhead. The denominator is original source duration; encoded priming and end padding are included in payload bytes.

| Nominal kbps | LAME-X mp3PRO | Nero mp3PRO | xHE-AAC | Opus |
|---:|---:|---:|---:|---:|
| 48 | 48.20 | 48.21 | 48.70 | 48.04 |
| 64 | 64.27 | 64.28 | 64.92 | 64.06 |
| 96 | 96.40 | 96.42 | 96.09 | 96.09 |

Both mp3PRO encoders use the nominal CBR audio-frame bitrate exactly. mp3PRO and xHE-AAC decoded at 44,100 Hz; Opus decoded at its native 48,000 Hz. These are matched nominal-rate comparisons, **not an exact achieved-bitrate-matched test**.

### Scores by source category

Each category contains ten samples; each sample has equal weight.

| Nominal kbps | Category | Samples | Current LAME-X | Nero | xHE-AAC | Opus |
|---:|---|---:|---:|---:|---:|---:|
| 48 | Problematic | 10 | 4.092 | 3.799 | 4.052 | 3.772 |
| 48 | Billboard | 10 | 4.390 | 4.094 | 4.296 | 4.314 |
| 48 | Classical | 10 | 4.200 | 3.866 | 4.108 | 3.997 |
| 48 | HA Various | 10 | 4.335 | 4.046 | 4.284 | 4.276 |
| 64 | Problematic | 10 | 4.177 | 3.855 | 4.362 | 3.892 |
| 64 | Billboard | 10 | 4.451 | 4.109 | 4.513 | 4.370 |
| 64 | Classical | 10 | 4.319 | 3.952 | 4.368 | 4.076 |
| 64 | HA Various | 10 | 4.402 | 4.081 | 4.472 | 4.277 |
| 96 | Problematic | 10 | 4.416 | 4.249 | 4.447 | 4.206 |
| 96 | Billboard | 10 | 4.534 | 4.469 | 4.577 | 4.477 |
| 96 | Classical | 10 | 4.455 | 4.204 | 4.448 | 4.321 |
| 96 | HA Various | 10 | 4.522 | 4.481 | 4.574 | 4.400 |

## LAME-X LC-Stereo at 48 kbps

LC-Stereo is compared separately against LAME-X conventional joint stereo at the same CBR target, using all 40 full samples.

| 48 kbps mode | Samples | Actual kbps | ViSQOL |
|---|---:|---:|---:|
| Conventional joint stereo | 40 | 48.20 | 4.254 |
| LC-Stereo | 40 | 48.20 | 4.416 |

LC-Stereo minus conventional stereo: **+0.162 ViSQOL**. This is a separate mode comparison, not a comparison against Nero LC-Stereo. LC-Stereo reconstructs the stereo image from a mono MPEG core; a mono-downmix metric cannot independently establish preservation of spatial quality.

## Methodology

- 40 Hydrogenaudio samples: Problematic, Billboard, Classical and HA Various (10 samples each); original lossless references 44,100 Hz stereo, 16-bit PCM, 6.63–30.76 seconds (15.61 minutes total).
- All source files were used in full, with encoder/decoder delay corrected and the same common aligned interval used across all rates and modes. The smallest interval retained 99.9614% of the full reference. No signal-dependent section selection or time stretching.
- 160 current native LAME-X encodes/decodes: 120 conventional stereo CBR and 40 LC-Stereo CBR. All historical reference measurement PCM hashes matched; 80 unchanged LAME-X bitstreams and decoded measurement PCM hashes matched exactly; 80 changed LAME-X pairs were fully rescored. The 360 previously scored competitor pairs are carried forward unchanged (not freshly decoded), for 520 current/historical matched score records.
- LAME-X production build uses Float32 MP3 core, dedicated Float64 SBR, AVX2/FMA3 dispatch profile, conventional joint stereo and LC-Stereo as specified, CBR, ReplayGain off. Poikosoft mpg123 enhanced mp3PRO decoder, Float32 output, active SBR/LC rendering. Native encodes retained required CBR frame rates and exact decoded sample counts; no concealment. The final production clean-up was independently verified byte-identical to the scored build on 510 native configuration/precision pairs, covering explicit and automatic profiles, CBR/ABR/VBR, mono, conventional stereo and LC-Stereo at 32, 44.1 and 48 kHz.
- Nero: Highest Quality 44.1 kHz conventional stereo files with same enhanced mp3PRO decoder. Fraunhofer xHE-AAC IIS-encoded xHE-AAC MP4 files, FDK AAC SDK Float32 decoder, limiter and DRC/level adjustment disabled. Opus encoded files, FFmpeg 7.1.6 libopus Float32 decoder. 
- Original Google ViSQOL v3.3.3 audio-mode 32-band model, JAX implementation, nu-SVR MOS-LQO, single mono downmix at 48 kHz. Each full common interval evaluated as one score; global alignment, SPL matching, optimal monotonic patch matching and fine realignment enabled. Double arithmetic stereo downmix precedes rational measurement resampling; same historical zero-phase Kaiser polyphase FIR (beta 14, normalized cutoff 1/max(up, down), filter length 2 × 256 × max(up, down) + 1). Native 48 kHz bypasses resampling.
- Both prior and refreshed scores use the same direct double four-biquad Gammatone response reset per analysis window, original frequency bands and trained audio mapper. Execution of refreshed scores is staged for efficiency; original operations and active-length masks are retained. Across 40 exact-hash, full-sample historical controls, the mean absolute MOS difference was 0.000000572, maximum 0.000007629; 35 were numerically exact. Independent parity against the native Google C++ executable has not been verified.
- Arithmetic per-source MOS-LQO and per-source effective payload bitrate means; no duration weighting. Build/scoring environment Linux x86-64, GCC 14.2, Python 3.12, JAX/JAXLIB 0.9.0.1, NumPy 2.3.5, SciPy 1.17.0, FFmpeg 7.1.6.

## Interpretation

ViSQOL is an objective perceptual model. Small differences cannot be treated as proof of audibility, and neither stereo-image fidelity nor listener preference is comprehensively measured by the mono-downmix score. A result containing Nero concealment characterizes the end-to-end playback chain tested here, not necessarily the Nero encoder in isolation. Objective results are not a substitute for controlled subjective listening tests.
