/*
 * LAME-X optional encoder features.
 *
 * Edit the values below (1 = enabled, 0 = compiled out) and rebuild the
 * entire library and frontend. Both extensions are enabled by default.
 * A compiler -D override is also supported for reproducible build presets;
 * use the same setting throughout the build.
 */
#ifndef LAME_CONFIG_FEATURES_H
#define LAME_CONFIG_FEATURES_H

#ifndef LAME_ENABLE_MP3PRO
#define LAME_ENABLE_MP3PRO 1
#endif

#ifndef LAME_ENABLE_MP3X
#define LAME_ENABLE_MP3X 1
#endif

#endif
