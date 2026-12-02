// The single translation unit that compiles miniaudio. Decoding and encoding
// are done by FFmpeg, so miniaudio is built for device playback only.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
