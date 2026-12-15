#pragma once

// Private C boundary keeps third-party symbols out of the public link API.
#ifdef __cplusplus
extern "C" {
#endif
int simplegl_image_info(const char* path, int* width, int* height);
unsigned char* simplegl_image_load_rgba(const char* path, int* width, int* height);
int simplegl_image_info_memory(const void* data, int size, int* width, int* height);
unsigned char* simplegl_image_load_rgba_memory(const void* data, int size, int* width, int* height);
void simplegl_image_free(void* pixels);
const char* simplegl_image_failure(void);
#ifdef __cplusplus
}
#endif
