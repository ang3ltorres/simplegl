/* Compile the audio implementation exactly once, using GCC as C.
   The bundled Vorbis declarations must precede miniaudio's implementation. */
#define STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#undef STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>
