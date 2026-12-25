// The one translation unit that compiles miniaudio (and stb_vorbis, for OGG).
#define STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c" // declarations first: miniaudio detects them and enables Vorbis

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#undef STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c"
