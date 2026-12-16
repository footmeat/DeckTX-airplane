/* The H.264 encoder: minih264 by Lieff, dedicated to the public domain (CC0). A single-header C library, compiled
 * here as C, apart from the MP4 writer (they share some internal names). */
#define MINIH264_IMPLEMENTATION
#define H264E_ENABLE_DENOISE 0
#define H264E_SVC_API 0
#define H264E_MAX_THREADS 0
#include "../third_party/minih264e.h"
