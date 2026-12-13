// Diagnostic only: reproduce a software-driver leak without linking simplegl.
#include <SDL3/SDL.h>
#include <GLES3/gl3.h>

int main() {
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) return 2;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window* window = SDL_CreateWindow("Mesa diagnostic", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!window || !context) return 3;
    const char* vertex = "#version 300 es\nvoid main(){ const vec2 p[3]=vec2[3](vec2(-1,-1),vec2(1,-1),vec2(0,1)); gl_Position=vec4(p[gl_VertexID],0,1); }";
    const char* fragment = "#version 300 es\nprecision mediump float; out vec4 c; void main(){ c=vec4(1,0,0,1); }";
    GLuint vs = glCreateShader(GL_VERTEX_SHADER);
    GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vertex, nullptr);
    glShaderSource(fs, 1, &fragment, nullptr);
    glCompileShader(vs);
    glCompileShader(fs);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glUseProgram(program);
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 32, 32);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glFinish();
    glUseProgram(0);
    glDeleteProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glDeleteVertexArrays(1, &vao);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
