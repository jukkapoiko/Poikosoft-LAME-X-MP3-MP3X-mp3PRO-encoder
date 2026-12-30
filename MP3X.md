# MP3X (MP3 eXtended)

MP3X is the full-sample-rate spectral-band replication extension of
LAME-X. It combines a standard MPEG-1 Layer III core and the MXJ
enhancement payload using a joint adaptive encoding algorithm.

- MPEG-1 CBR carrier rates: 64/80/96/112/128/160/192/224/256/320 kbps total.
- ABR targets 64-320 kbps and fractional VBR quality V0-V9.999. All audio
  frames use the same legal indexed 64-320 kbps carrier range; optional
  `-b` / `-B` bounds restrict the variable-rate modes. Total carrier rates
  include MP3 and MXJ payloads.
- Native sample rate 32/44.1/48 kHz, mono or stereo; no resampling.
- The adaptive joint core and SBR objective uses useful payload capacity,
  retained psychoacoustic demand, estimated reconstruction distortion,
  exact envelope record cost, native-core bandwidth/legacy preservation,
  SFB21 risk and bounded crossover movement. No bitrate-specific profiles.
- Legacy decoders reproduce the ordinary MPEG-1 core. The compatible decoder
  reconstructs the extension from the MXJ ancillary payload (wire discriminator
  2). The native bit reservoir, stereo lookahead, and legacy gapless/tag
  paths are preserved.
- MP3X is opt-in. CBR: `lame --mp3x -b 128 input.wav output.mp3`; ABR:
  `lame --mp3x --abr 128 input.wav output.mp3`; VBR:
  `lame --mp3x -V4 input.wav output.mp3`.
- C API before initialization: `lame_set_mp3x_profile(gfp, 5)` enables
  MP3X; value 0 disables it. The numeric value 5 is retained for ABI
  compatibility. No other profiles exist. The CLI switch `--mp3x` takes
  no argument.
- Cannot combine with mp3PRO, free format, sample-rate conversion,
  highpass, compression ratio, decode-only or nogap.
- `LAME_ENABLE_MP3X` in `include/lame_config.h` defaults to 1. Set 0 and
  clean-rebuild to exclude the feature. See [FEATURE-SWITCHES.md](FEATURE-SWITCHES.md).
- The legacy-core objective weight is fixed at 1.0.
- Tagged streams carry an eight-byte identification extension following the
  standard Info/Xing/LAME metadata. See [MP3X-INFO-TAG.TXT](MP3X-INFO-TAG.TXT).
  Tagless streams are also supported; actual MXJ packet validation controls
  enhancement, not the presence of the optional identifier.

## Shared optimizer and rate control

CBR supplies the fixed physical carrier size. ABR selects legal frame sizes
from full-rate perceptual entropy and cumulative physical-bit error, with
padding included in that accounting. At a requested minimum or maximum
carrier bound the only feasible rate is that bound. The normal LAME
metadata frame is an additional file overhead.

VBR measures one provisional native quantization on the original
spectrum, without future reservoir borrowing. Cumulative retained spectral
bit demand is estimated from actual quantized-symbol complexity, using the
native quantizer's Huffman and scalefactor costs. For each legal carrier the
rate selector predicts the adaptive crossover, estimates the compact MXJ record
size and weights potential spectral savings by the SBR reconstruction risk.
The smallest feasible carrier is selected; the trial state is restored.

For full-rate operation, a continuous extra noise allowance in the trial
alone extends the useful low-quality range. For fractional quality q in
[0,10), the estimated allowed distortion is multiplied by
`10^(2.2 * (q/10)^4)` (up to approximately 22 dB). This is one smooth
V-quality demand law, not a bitrate-specific profile or a target-rate
lookup. Actual core quantization and the final joint objective are not relaxed.
The fractional V4-to-V5 native-low preset transition and psychoacoustic
partition interpolation are corrected for MP3X VBR only. The native MP3
presets and CBR/ABR psychoacoustics are unchanged. VBR is quality-driven;
its average bitrate depends on the source, and at physical rate endpoints
frames can naturally become fixed-rate. The user can specify `-b` and `-B`
bounds.

All three modes then invoke the same adaptive crossover/envelope search,
reserve the actual MXJ packet length, and use the shared reservoir-aware
core quantization and stereo lookahead. Queued frames retain their selected
rate index, physical byte count, padding and actual MXJ record. Standard
MPEG metadata remains unchanged except for the optional identification
extension.

## Efficient VBR carrier evaluation

The VBR carrier selector preserves provisional native quantization, its error
handling, the fractional quality law, the exact carrier acceptance objective
and the shared final adaptive search. It reuses frame-local calculations:

- Cache repeated nonzero quantized-symbol `1 + log1p(ix)` weights within
  one provisional frame. Keep the original accumulation order and use
  the original expression for uncached values/excess-precision targets.
- Use the exact maximum frame budget directly for a legal MPEG-1 MP3X
  native VBR trial instead of repeating lower-rate reservoir calculations.
  Fixed carrier bounds still run the provisional quantizer and its error
  path, but do not require spectral extraction or crossover prediction.
- Reject a candidate early only when its nonnegative-risk optimistic lower
  bound exceeds the physical frame capacity. Lazily prepare the original
  coded-domain spectrum for feasible candidates. Reuse an envelope length
  for the same cut/tolerance and reconstruction cost for the same cut.
- Skip unused PE and finite retained-log sums in the zero-pressure
  VBR carrier proxy; preserve ordered energy accumulation and the
  original retained-log path for extreme finite inputs.

No new persistent caches or heap allocations are needed for this work.
CBR, ABR and the final VBR crossover/quantization logic share the same
adaptive encoding objective. Exact per-frame symbol weights are cached only
where floating-point expression evaluation uses binary64 precision
(including the scalar dispatch path on those targets).

## Argument validation

Only 0 denotes an unset variable-rate bound. Negative bounds and rates
outside the legal MPEG-1 indexes fail MP3X initialization. MP3X CLI ABR
requests outside 64-320 kbps (or 64000-320000 bps when using the inherited
bps notation) fail rather than being rounded or clamped into range.
Ordinary MP3/mp3PRO retain their previous argument handling.

## Validation and quality interpretation

Objective audio-quality measurements use the original full-band Google
ViSQOL v3.3.3 model (JAX audio-mode port at 48 kHz with mono downmix).
The metric is useful for comparisons but is not a subjective listening test;
it does not independently establish preservation of stereo imaging. The
measured results are finite-corpus estimates, not a universal quality
guarantee. Broader listening and native Windows Release tests remain
separate from the Linux verification.

Enhanced decoding requires a compatible MP3X decoder. Existing MPEG-1
decoders ignore the enhancement payload and decode the retained MP3 core,
at its native sample rate. The enhanced and legacy output have the same
sample rate while their effective bandwidth may differ.
