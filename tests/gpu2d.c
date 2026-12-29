/* A GLES3 window on the private test display or a physical EGL device for
 * headless integration. Stream the same command list as a raylib client. */
#include "../gpu2d.h"
#include <EGL/eglext.h>
#include <assert.h>
#include <stdio.h>

static EGLDisplay device_display(void) {
  PFNEGLQUERYDEVICESEXTPROC devices =
      (PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
  PFNEGLGETPLATFORMDISPLAYEXTPROC display =
      (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
  EGLDeviceEXT ids[16];
  EGLint count = 0;
  assert(devices && display && devices(16, ids, &count));
  for (int i = 0; i < count; i++) {
    EGLDisplay d = display(EGL_PLATFORM_DEVICE_EXT, ids[i], NULL);
    if (!d || !eglInitialize(d, NULL, NULL)) {
      continue;
    }
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLConfig config;
    EGLint n = 0;
    assert(eglChooseConfig(d, attrs, &config, 1, &n) && n);
    const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, ctx);
    assert(c && eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c));
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    fprintf(stderr, "EGL device %d: %s\n", i, renderer);
    if (renderer && !strstr(renderer, "llvmpipe") && !strstr(renderer, "softpipe") &&
        !strstr(renderer, "swrast")) {
      return d;
    }
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglTerminate(d);
  }
  return EGL_NO_DISPLAY;
}

static int append_quad(int *out, int id, int left, int top, int right, int bottom,
                       DrawColor tint, int clip) {
  int words[16] = {DRAW_STATE, id, 0, 0, 1};
  if (clip) {
    float box[] = {4, 2, 8, 4};
    words[9] = 1;
    memcpy(words + 10, box, sizeof box);
  }
  memcpy(out, words, sizeof words);
  DrawVertex v[] = {{left, top, 0, 0, tint},
                    {left, bottom, 0, 1, tint},
                    {right, bottom, 1, 1, tint},
                    {right, top, 1, 0, tint}};
  out[16] = DRAW_SHAPE | (4 << 8);
  memcpy(out + 17, v, sizeof v);
  return 37;
}

static void check(Gl2d *g, SDL_Window *window) {
  DrawSurface s = {0}, cpu = {0};
  DrawColor white = {255, 255, 255, 255};
  int list[1024] = {DRAW_CLEAR, 0, 32, 16};
  int n = 4;
  for (int i = 1; i <= 10; i++) {
    DrawColor tex[4] = {{i * 12, 60, 30, 255},
                        {255, 90, 0, 255},
                        {0, 255, 60, 255},
                        {100, 40, 50, 255}};
    assert(gl2d_texture(g, &s, i, 2, (char *)tex, sizeof tex));
    assert(draw_texture(&cpu, i, 2, (char *)tex, sizeof tex));
    assert(!(*draw_slot(&s, i))->pixels);
    n += append_quad(list + n, i, 3 * i - 3, 0, 3 * i - 1, 8, white, 0);
  }
  n += append_quad(list + n, 0, 0, 0, 16, 9, (DrawColor){100, 255, 70, 255}, 1);
  n += append_quad(list + n, 1, 0, 8, 16, 16, white, 0);
  for (int i = 0; i < 3; i++) {
    if (i == 2) {
      int32_t patch[] = {0, 1, 0xff0366fe};
      assert(!gl2d_region(&s, 1, 4, (char *)patch, sizeof patch));
      assert(gl2d_region(&s, 1, 1, (char *)patch, sizeof patch));
      assert(draw_texture_region(&cpu, 1, 1, (char *)patch, sizeof patch));
      assert(!s.frame_size);
    }
    assert(gl2d_commands(g, &s, (char *)list, n * 4));
    assert(s.frame_size == (size_t)n * 4);
    assert(draw_run(&cpu, (char *)list, n * 4));
    if (window) {
      assert(gl2d_show(g, &s, window));
    }
    DrawColor pixels[32 * 16];
    glReadPixels(0, 0, 32, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    assert(!memcmp(pixels, cpu.pixels, sizeof pixels));
  }
  assert(!gl2d_commands(g, &s, (char *)list, n * 4 - 1));
  assert(!gl2d_commands(g, &s, (char *)list, 2));
  assert(gl2d_texture(g, &s, 1, 0, NULL, 0));
  assert(!gl2d_commands(g, &s, (char *)list, n * 4));
  list[2] = 48;
  list[3] = 24;
  assert(gl2d_commands(g, &s, (char *)list, 16));
  assert(s.width == 48 && s.height == 24);
  n = append_quad(list, 0, 0, 0, 24, 16, (DrawColor){255, 0, 0, 128}, 0);
  assert(gl2d_commands(g, &s, (char *)list, n * 4));
  DrawColor sample;
  glReadPixels(2, 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &sample);
  assert(sample.r == 128 && !sample.g && !sample.b && sample.a == 64);
  /* Mix a split mesh pass and a sprite in one canvas. An asymmetric
   * triangle catches a flipped resolve. Transparent corners keep the red. */
  const char source[] =
      "in vec3 vertexPosition; void main(){gl_Position=vec4(vertexPosition,1.0); }\n\0"
      "out vec4 color; void main(){color=vec4(0,1,0,1); }\n";
  char log[512] = {0};
  assert(gpu_program(&g->mesh, 1, source, sizeof source - 1, log, sizeof log));

  struct {
    int head[3];
    float pos[9];
  } mesh = {{3, 0, 1}, {-1, 1, 0, -1, -1, 0, 1, 1, 0}};

  assert(gpu_mesh(&g->mesh, 1, (char *)&mesh, sizeof mesh));
  int pass[] = {GPU_BEGIN, GPU_DRAW | (7 << 8), 1, 1, 0, 0, 0, 1, 1, GPU_END};
  assert(gl2d_commands(g, &s, (char *)pass, sizeof pass - 4));
  assert(g->mesh.open && !g->mesh.pixels);
  list[0] = GPU_END;
  n = 1 + append_quad(list + 1, 0, 0, 0, 3, 3, white, 0);
  assert(gl2d_commands(g, &s, (char *)list, n * 4));
  assert(!g->mesh.open && !s.frame_size);
  DrawColor output[48 * 24];
  glReadPixels(0, 0, 48, 24, GL_RGBA, GL_UNSIGNED_BYTE, output);
  assert(output[48 + 1].r == 255 && output[48 + 1].g == 255);
  assert(output[5 * 48 + 14].g == 255 && output[5 * 48 + 14].r == 0);
  assert(output[15 * 48 + 22].r == 128 && output[15 * 48 + 22].g == 0);
  int invalid[] = {GPU_UNIFORM | (6 << 8), 1, 0, 1, 32, 0, 0};
  assert(!gl2d_commands(g, &s, (char *)invalid, sizeof invalid));
  draw_free(&s);
  draw_free(&cpu);
  puts("GPU 2D: multi-texture batches, order, clip, reuse, patches, resize, alpha, 3D "
       "composite and "
       "invalid lists passed");
}

int main(int argc, char **argv) {
  Gl2d g = {0};
  if (argc == 2 && !strcmp(argv[1], "--device")) {
    EGLDisplay d = device_display();
    if (!d) {
      fprintf(stderr, "No physical GLES device available\n");
      return 2;
    }
    assert(gl2d_init(&g));
    check(&g, NULL);
    gl2d_close(&g);
    EGLContext c = eglGetCurrentContext();
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, c);
    eglTerminate(d);
  } else {
    assert(!SDL_Init(SDL_INIT_VIDEO));
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *window = SDL_CreateWindow("2D", 0, 0, 32, 16, SDL_WINDOW_OPENGL);
    assert(window && gl2d_open(&g, window));
    check(&g, window);
    gl2d_close(&g);
    SDL_DestroyWindow(window);
    SDL_Quit();
  }
}
