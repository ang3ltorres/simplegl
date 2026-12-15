// One implementation object, linked only when load_texture() is used.
#include "image_backend.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

int simplegl_image_info(const char* path, int* width, int* height) {
    int channels = 0;
    return stbi_info(path, width, height, &channels);
}
unsigned char* simplegl_image_load_rgba(const char* path, int* width, int* height) {
    int channels = 0;
    return stbi_load(path, width, height, &channels, STBI_rgb_alpha);
}
int simplegl_image_info_memory(const void* data, int size, int* width, int* height) {
    int channels = 0;
    return stbi_info_from_memory(data, size, width, height, &channels);
}
unsigned char* simplegl_image_load_rgba_memory(const void* data, int size, int* width, int* height) {
    int channels = 0;
    return stbi_load_from_memory(data, size, width, height, &channels, STBI_rgb_alpha);
}
void simplegl_image_free(void* pixels) { stbi_image_free(pixels); }
const char* simplegl_image_failure(void) { return stbi_failure_reason(); }
