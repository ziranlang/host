/* 3D meshes with GLSL programs for the native window host. A pass is drawn in
 * an offscreen OpenGL ES 3 framebuffer and then laid over the canvas, so 2D
 * drawing before and after it keeps its order. */
#ifndef ZIRAN_HOST_GPU_H
#define ZIRAN_HOST_GPU_H

#include "draw.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdio.h>

enum { GPU_ATTRIBUTES = 4, GPU_SAMPLES = 4 };

enum { GPU_BEGIN = DRAW_GPU, GPU_END, GPU_DRAW, GPU_UNIFORM };

typedef struct GpuItem {
  int id, count, indexed;
  GLuint name, buffers[2];
  struct GpuItem *next;
} GpuItem;

typedef struct {
  EGLDisplay display;
  EGLContext context;
  EGLSurface surface;
  EGLint major;
  int failed, open, width, height, samples, shared;
  GLuint draw, resolve, color, depth, texture;
  DrawColor *pixels;
  GpuItem *programs, *meshes, *textures;
} Gpu;

static int gpu_start(Gpu *g, EGLNativeDisplayType native) {
  if (g->context) {
    return eglMakeCurrent(g->display, g->surface, g->surface, g->context) == EGL_TRUE;
  }
  if (g->failed) {
    return 0;
  }
  g->failed = 1;
  EGLint config_attributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLint surface_attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
  EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLConfig config;
  EGLint count = 0;
  g->display = eglGetDisplay(native);
  if (!g->display || !eglInitialize(g->display, NULL, NULL)) {
    return 0;
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API) ||
      !eglChooseConfig(g->display, config_attributes, &config, 1, &count) || !count) {
    return 0;
  }
  g->surface = eglCreatePbufferSurface(g->display, config, surface_attributes);
  g->context = eglCreateContext(g->display, config, EGL_NO_CONTEXT, context_attributes);
  if (!g->surface || !g->context ||
      !eglMakeCurrent(g->display, g->surface, g->surface, g->context)) {
    if (g->context) {
      eglDestroyContext(g->display, g->context);
    }
    if (g->surface) {
      eglDestroySurface(g->display, g->surface);
    }
    g->context = NULL;
    g->surface = NULL;
    return 0;
  }
  GLint samples = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &samples);
  g->samples = samples < GPU_SAMPLES ? samples : GPU_SAMPLES;
  g->failed = 0;
  return 1;
}

static void gpu_target_free(Gpu *g) {
  glDeleteFramebuffers(1, &g->draw);
  glDeleteFramebuffers(1, &g->resolve);
  glDeleteRenderbuffers(1, &g->color);
  glDeleteRenderbuffers(1, &g->depth);
  glDeleteTextures(1, &g->texture);
  free(g->pixels);
  g->draw = g->resolve = g->color = g->depth = g->texture = 0;
  g->pixels = NULL;
  g->width = g->height = 0;
}

/* The display stays initialized: SDL or another service may share it. */
static void gpu_free(Gpu *g) {
  if (g->context) {
    eglMakeCurrent(g->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(g->display, g->context);
    eglDestroySurface(g->display, g->surface);
  }
  GpuItem *lists[] = {g->programs, g->meshes, g->textures};
  for (int i = 0; i < 3; i++) {
    while (lists[i]) {
      GpuItem *next = lists[i]->next;
      free(lists[i]);
      lists[i] = next;
    }
  }
  free(g->pixels);
  *g = (Gpu){0};
}

static GpuItem *gpu_find(GpuItem *list, int id) {
  while (list && list->id != id) {
    list = list->next;
  }
  return list;
}

static GpuItem *gpu_add(GpuItem **list, int id) {
  GpuItem *item = calloc(1, sizeof *item);
  if (item) {
    item->id = id;
    item->next = *list;
    *list = item;
  }
  return item;
}

static GpuItem *gpu_take(GpuItem **list, int id) {
  for (; *list; list = &(*list)->next) {
    if ((*list)->id == id) {
      GpuItem *item = *list;
      *list = item->next;
      return item;
    }
  }
  return NULL;
}

static void gpu_texture_drop(Gpu *g, int id) {
  GpuItem *item = gpu_take(&g->textures, id);
  if (item) {
    glDeleteTextures(1, &item->name);
    free(item);
  }
}

static GLuint gpu_shader(GLenum kind, const char *source, size_t size, char *log,
                         size_t capacity) {
  /* raylib programs are written for desktop GLSL. The language is the same
   * apart from its name and the default precision. */
  static const char header[] = "#version 300 es\nprecision highp float;\n"
                               "precision highp int;\nprecision highp sampler2D;\n";
  const char *version =
      size > 8 && !memcmp(source, "#version", 8) ? memchr(source, '\n', size) : NULL;
  if (version) {
    size -= (size_t)(version - source);
    source = version;
  }
  const char *parts[] = {header, source};
  GLint lengths[] = {(GLint)sizeof header - 1, (GLint)size};
  GLuint shader = glCreateShader(kind);
  glShaderSource(shader, 2, parts, lengths);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    glGetShaderInfoLog(shader, (GLsizei)capacity, NULL, log);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

/* BYTES holds the vertex source, a zero byte and the fragment source. */
static int gpu_program(Gpu *g, int id, const char *bytes, size_t size, char *log,
                       size_t capacity) {
  const char *split = memchr(bytes, 0, size);
  if (!split) {
    return 0;
  }
  size_t first = (size_t)(split - bytes);
  GLuint vertex = gpu_shader(GL_VERTEX_SHADER, bytes, first, log, capacity);
  GLuint fragment = vertex ? gpu_shader(GL_FRAGMENT_SHADER, split + 1, size - first - 1,
                                        log, capacity)
                           : 0;
  GLuint name = fragment ? glCreateProgram() : 0;
  GLint ok = 0;
  if (name) {
    static const char *const names[GPU_ATTRIBUTES] = {
        "vertexPosition", "vertexTexCoord", "vertexNormal", "vertexColor"};
    glAttachShader(name, vertex);
    glAttachShader(name, fragment);
    for (int i = 0; i < GPU_ATTRIBUTES; i++) {
      glBindAttribLocation(name, i, names[i]);
    }
    glLinkProgram(name);
    glGetProgramiv(name, GL_LINK_STATUS, &ok);
    if (!ok) {
      glGetProgramInfoLog(name, (GLsizei)capacity, NULL, log);
    }
  }
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  GpuItem *item = ok ? gpu_add(&g->programs, id) : NULL;
  if (!item) {
    glDeleteProgram(name);
    return 0;
  }
  item->name = name;
  return 1;
}

static void gpu_program_drop(Gpu *g, int id) {
  GpuItem *item = gpu_take(&g->programs, id);
  if (item) {
    glDeleteProgram(item->name);
    free(item);
  }
}

static void gpu_mesh_drop(Gpu *g, int id) {
  GpuItem *item = gpu_take(&g->meshes, id);
  if (item) {
    glDeleteBuffers(2, item->buffers);
    glDeleteVertexArrays(1, &item->name);
    free(item);
  }
}

/* A mesh is a header (vertices, indices, attribute mask) followed by the
 * present arrays in the order position, texture coordinate, normal, color and
 * 16-bit index. */
static int gpu_mesh(Gpu *g, int id, const char *bytes, size_t size) {
  static const int widths[GPU_ATTRIBUTES] = {12, 8, 12, 4};
  uint32_t head[3];
  gpu_mesh_drop(g, id);
  if (size < sizeof head) {
    return 0;
  }
  memcpy(head, bytes, sizeof head);
  if (!head[0] || head[0] > 1u << 24 || head[1] > 1u << 26 || !(head[2] & 1)) {
    return 0;
  }
  size_t vertices = 0;
  for (int i = 0; i < GPU_ATTRIBUTES; i++) {
    vertices += head[2] & 1u << i ? (size_t)widths[i] * head[0] : 0;
  }
  if (size != sizeof head + vertices + (size_t)head[1] * 2) {
    return 0;
  }
  bytes += sizeof head;
  for (uint32_t i = 0; i < head[1]; i++) {
    uint16_t index;
    memcpy(&index, bytes + vertices + (size_t)i * 2, 2);
    if (index >= head[0]) {
      return 0;
    }
  }
  GpuItem *item = gpu_add(&g->meshes, id);
  if (!item) {
    return 0;
  }
  item->indexed = head[1] != 0;
  item->count = (int)(head[1] ? head[1] : head[0]);
  glGenVertexArrays(1, &item->name);
  glGenBuffers(2, item->buffers);
  glBindVertexArray(item->name);
  glBindBuffer(GL_ARRAY_BUFFER, item->buffers[0]);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vertices, bytes, GL_STATIC_DRAW);
  size_t offset = 0;
  for (int i = 0; i < GPU_ATTRIBUTES; i++) {
    if (!(head[2] & 1u << i)) {
      continue;
    }
    glEnableVertexAttribArray((GLuint)i);
    glVertexAttribPointer((GLuint)i, widths[i] / (i == 3 ? 1 : 4),
                          i == 3 ? GL_UNSIGNED_BYTE : GL_FLOAT, i == 3, 0,
                          (const void *)offset);
    offset += (size_t)widths[i] * head[0];
  }
  if (item->indexed) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, item->buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)head[1] * 2, bytes + vertices,
                 GL_STATIC_DRAW);
  }
  glBindVertexArray(0);
  return glGetError() == GL_NO_ERROR;
}

static int gpu_target(Gpu *g, int width, int height) {
  if (g->draw && g->width == width && g->height == height) {
    return 1;
  }
  gpu_target_free(g);
  if (!g->shared) {
    g->pixels = malloc((size_t)width * height * 4);
    if (!g->pixels) {
      return 0;
    }
  }
  glGenFramebuffers(1, &g->draw);
  glGenFramebuffers(1, &g->resolve);
  glGenRenderbuffers(1, &g->color);
  glGenRenderbuffers(1, &g->depth);
  glGenTextures(1, &g->texture);
  glBindFramebuffer(GL_FRAMEBUFFER, g->draw);
  glBindRenderbuffer(GL_RENDERBUFFER, g->color);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, g->samples, GL_RGBA8, width,
                                   height);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                            g->color);
  glBindRenderbuffer(GL_RENDERBUFFER, g->depth);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, g->samples, GL_DEPTH_COMPONENT24,
                                   width, height);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                            g->depth);
  int ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, g->resolve);
  glBindTexture(GL_TEXTURE_2D, g->texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               NULL);
  glBindTexture(GL_TEXTURE_2D, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         g->texture, 0);
  ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (!ok) {
    gpu_target_free(g);
    return 0;
  }
  g->width = width;
  g->height = height;
  return 1;
}

static int gpu_begin(Gpu *g, const DrawSurface *s) {
  if ((!g->shared && (!g->context || !s->pixels)) || !s->width ||
      !gpu_target(g, s->width, s->height)) {
    return 0;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, g->draw);
  glViewport(0, 0, s->width, s->height);
  glDisable(GL_SCISSOR_TEST);
  glFrontFace(GL_CCW);
  glBlendEquation(GL_FUNC_ADD);
  glBindSampler(0, 0);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                      GL_ONE_MINUS_SRC_ALPHA);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  g->open = 1;
  return 1;
}

/* Lay the pass over the canvas. Its colors are premultiplied. */
static int gpu_end(Gpu *g, DrawSurface *s) {
  if (!g->open) {
    return 0;
  }
  g->open = 0;
  int w = g->width, h = g->height;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, g->draw);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g->resolve);
  glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  if (g->shared) {
    return glGetError() == GL_NO_ERROR;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, g->resolve);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, g->pixels);
  if (glGetError() != GL_NO_ERROR || w != s->width || h != s->height) {
    return 0;
  }
  for (int y = 0; y < h; y++) {
    const DrawColor *from = g->pixels + (size_t)(h - 1 - y) * w;
    DrawColor *to = s->pixels + (size_t)y * w;
    for (int x = 0; x < w; x++) {
      DrawColor c = from[x];
      if (c.a == 255) {
        to[x] = c;
      } else if (c.a || c.r || c.g || c.b) {
        int keep = 255 - c.a;
        int r = c.r + (to[x].r * keep + 127) / 255;
        int gr = c.g + (to[x].g * keep + 127) / 255;
        int b = c.b + (to[x].b * keep + 127) / 255;
        int a = c.a + (to[x].a * keep + 127) / 255;
        to[x] =
            (DrawColor){(uint8_t)(r > 255 ? 255 : r), (uint8_t)(gr > 255 ? 255 : gr),
                        (uint8_t)(b > 255 ? 255 : b), (uint8_t)(a > 255 ? 255 : a)};
      }
    }
  }
  return 1;
}

/* NAME ends with a zero byte. COUNT is the number of vectors or matrices. */
static int gpu_uniform(Gpu *g, int program, int type, int count, const char *name,
                       const void *values) {
  GpuItem *item = gpu_find(g->programs, program);
  if (!item) {
    return 0;
  }
  GLint at = glGetUniformLocation(item->name, name);
  glUseProgram(item->name);
  switch (type) {
  case 0:
    glUniform1fv(at, count, values);
    break;
  case 1:
    glUniform2fv(at, count, values);
    break;
  case 2:
    glUniform3fv(at, count, values);
    break;
  case 3:
    glUniform4fv(at, count, values);
    break;
  case 4:
    glUniform1iv(at, count, values);
    break;
  case 5:
    glUniform2iv(at, count, values);
    break;
  case 6:
    glUniform3iv(at, count, values);
    break;
  case 7:
    glUniform4iv(at, count, values);
    break;
  case 16:
    glUniformMatrix4fv(at, count, GL_FALSE, values);
    break;
  default:
    return 0;
  }
  return 1;
}

static int gpu_texture(Gpu *g, const DrawSurface *s, int id, int filter, int wrap) {
  GpuItem *item = gpu_find(g->textures, id);
  glActiveTexture(GL_TEXTURE0);
  if (!item) {
    const DrawTexture *t = s->textures;
    while (t && t->id != id) {
      t = t->next;
    }
    if (g->shared) {
      if (!t || !t->gpu_name) {
        return 0;
      }
      glBindTexture(GL_TEXTURE_2D, t->gpu_name);
    } else {
      item = t ? gpu_add(&g->textures, id) : NULL;
      if (!item) {
        return 0;
      }
      glGenTextures(1, &item->name);
      glBindTexture(GL_TEXTURE_2D, item->name);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->width, t->height, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, t->pixels);
    }
  }
  if (item) {
    glBindTexture(GL_TEXTURE_2D, item->name);
  }
  GLint sampling = filter ? GL_LINEAR : GL_NEAREST;
  GLint edge = wrap == 0   ? GL_REPEAT
               : wrap == 2 ? GL_MIRRORED_REPEAT
                           : GL_CLAMP_TO_EDGE;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sampling);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sampling);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, edge);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, edge);
  return 1;
}

static int gpu_draw(Gpu *g, const DrawSurface *s, const int32_t *w) {
  GpuItem *program = gpu_find(g->programs, w[0]), *mesh = gpu_find(g->meshes, w[1]);
  if (!g->open || !program || !mesh || (w[2] && !gpu_texture(g, s, w[2], w[3], w[4]))) {
    return 0;
  }
  if (w[5]) {
    glEnable(GL_CULL_FACE);
  } else {
    glDisable(GL_CULL_FACE);
  }
  glDepthMask(w[6] ? GL_TRUE : GL_FALSE);
  glUseProgram(program->name);
  glVertexAttrib4f(3, 1, 1, 1, 1);
  glBindVertexArray(mesh->name);
  if (mesh->indexed) {
    glDrawElements(GL_TRIANGLES, mesh->count, GL_UNSIGNED_SHORT, NULL);
  } else {
    glDrawArrays(GL_TRIANGLES, 0, mesh->count);
  }
  glBindVertexArray(0);
  return 1;
}

/* Run one GPU command of a draw list. A uniform is its program, type, count,
 * the size of its name in words, the padded name and the values. */
static int gpu_command(void *state, DrawSurface *s, int command, const int32_t *w,
                       int count) {
  static const int widths[] = {1, 2, 3, 4, 1, 2, 3, 4};
  Gpu *g = state;
  switch (command) {
  case GPU_BEGIN:
    return gpu_begin(g, s);
  case GPU_END:
    return gpu_end(g, s);
  case GPU_DRAW:
    return count == 7 && gpu_draw(g, s, w);
  case GPU_UNIFORM: {
    if ((!g->context && !g->shared) || count < 6 || w[3] < 1 || w[3] > 32 ||
        w[3] > count - 5 || w[2] < 1 || w[2] > 1024 ||
        ((const char *)(w + 4))[w[3] * 4 - 1]) {
      return 0;
    }
    int width = w[1] == 16 ? 16 : w[1] >= 0 && w[1] < 8 ? widths[w[1]] : 0;
    return width && count == 4 + w[3] + width * w[2] &&
           gpu_uniform(g, w[0], w[1], w[2], (const char *)(w + 4), w + 4 + w[3]);
  }
  default:
    return 0;
  }
}

#endif
