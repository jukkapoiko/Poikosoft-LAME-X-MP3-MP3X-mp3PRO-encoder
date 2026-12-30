# LAME-X v4.1.3 MP3X: optional encoder features

Edit `include/lame_config.h`; the two independent switches are enabled by
default:

```c
#define LAME_ENABLE_MP3PRO 1
#define LAME_ENABLE_MP3X   1
```

In that actual header, each definition is inside a corresponding
`#ifndef` guard to support consistent external compiler overrides if required.
Use **1** to include the feature and **0** to compile it out. Clean/rebuild all
library and CLI objects after changing either setting. No VS project define
is required; the shared VS props no longer force mp3PRO on.

| LAME_ENABLE_MP3PRO | LAME_ENABLE_MP3X | Encoding support |
|---:|---:|---|
| 1 | 1 | MP3, mp3PRO, MP3X (default) |
| 1 | 0 | MP3, mp3PRO |
| 0 | 1 | MP3, MP3X |
| 0 | 0 | MP3 only |

The normal MP3 default is unchanged: both optional codecs are **available**
in the default build, but neither is enabled for an encode unless requested.
When MP3X is compiled out, the native hybrid-domain SBR analysis, adaptive
crossover, packet buffers/lookahead storage, ancillary accounting, ABR/VBR carrier selection, quantizer
budget adjustments, and bitstream insertion are excluded. Ordinary MP3
psychoacoustics, the reservoir and lookahead remain.

The public API stays stable. `lame_set_mp3x_profile(gfp, 5)` enables
MP3X, using the stable public API value. Zero disables it. All other
profile values return -1; a compiled-out build also rejects value 5. Existing mp3PRO optional API behavior is unchanged.
The CLI omits disabled format options from help and rejects requests for
disabled encoders rather than silently encoding plain MP3. The export symbol
list and DEF ordinals are unchanged. Install both `lame.h` and
`lame_config.h` in the same include directory.

This switch does not remove the unrelated historical GTK MP3 frame analyzer
named mp3x. It controls the MP3X audio encoding extension only.

Use the same settings for every object and clean-rebuild after changing either feature. Native Windows / MSVC Release validation is required before distributing Windows binaries.
