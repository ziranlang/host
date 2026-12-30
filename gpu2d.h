/* Ordered 2D command lists for an OpenGL ES 3 window. The backing texture
 * survives swaps, partial submissions and explicit screenshot requests. */
#ifndef ZIRAN_HOST_GPU2D_H
#define ZIRAN_HOST_GPU2D_H
#include "gpu.h"
#include "x11_device.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <stddef.h>

enum { GL2D_SLOTS = 8, GL2D_VERTICES = 12288 };

typedef struct {
  DrawVertex vertex;
  float slot;
  DrawPlane plane;
} Gl2dVertex;

typedef struct {
  SDL_GLContext context;
#ifdef ZIRAN_HOST_X11_DEVICE_H
  X11Gpu *device;
#endif
  Gpu mesh;
  GLuint program, vao, buffer, canvas, target, samplers[2][3];
  GLint viewport, max_texture;
  Gl2dVertex *vertices;
  GLuint textures[GL2D_SLOTS], filters[GL2D_SLOTS];
  int count, slots;
  GLenum primitive;
  DrawState state;
  DrawBounds damage;
  int shown; /* The window has this frame. An exposure resets it. */
} Gl2d;

/* Keep image rows in upload order. The final GPU blit changes orientation.
 * Rectangles use the portable pixel-centre mapping even for fractional pans. */
static int gl2d_init(Gl2d *g) {
  static const char source[] =
      "in vec2 vertexPosition; in vec2 vertexTexCoord; in vec4 vertexColor;\n"
      "layout(location=4) in float slot; layout(location=5) in vec4 plane;\n"
      "uniform vec2 viewport; out vec2 uv; out vec4 tint; flat out int page; flat out "
      "vec4 mapping;\n"
      "void main(){ gl_Position=vec4(vertexPosition*(2.0/viewport)-1.0,0.0,1.0);\n"
      " uv=vertexTexCoord; tint=vertexColor; page=int(slot); mapping=plane; }\n\0"
      "uniform highp sampler2D atlas[8]; uniform vec2 viewport;\n"
      "in vec2 uv; in vec4 tint; flat in int page; flat in vec4 mapping; out vec4 "
      "color;\n"
      "void main(){vec2 p=uv; if(any(notEqual(mapping.zw,vec2(0.0)))) {\n"
      " vec2 xy=vec2(gl_FragCoord.x,viewport.y-gl_FragCoord.y)-0.5;\n"
      " p=mapping.xy+xy*mapping.zw; }\n"
      " if((page&16)!=0) p=abs(p); if((page&32)!=0) p.y=1.0-p.y;\n"
      " vec4 texel=vec4(1.0); switch(page&15){\n"
      "case 1: texel=texture(atlas[0],p);break; case 2: "
      "texel=texture(atlas[1],p);break;\n"
      "case 3: texel=texture(atlas[2],p);break; case 4: "
      "texel=texture(atlas[3],p);break;\n"
      "case 5: texel=texture(atlas[4],p);break; case 6: "
      "texel=texture(atlas[5],p);break;\n"
      "case 7: texel=texture(atlas[6],p);break; case 8: "
      "texel=texture(atlas[7],p);break; }\n"
      " color=floor(texel*tint*255.0+0.5)/255.0; }\n";
  Gpu shaders = {0};
  char log[1024] = {0};
  if (!gpu_program(&shaders, 1, source, sizeof source - 1, log, sizeof log)) {
    fprintf(stderr, "[gpu2d] shader error: %s\n", log);
    return 0;
  }
  g->program = shaders.programs->name;
  free(shaders.programs);
  glUseProgram(g->program);
  g->viewport = glGetUniformLocation(g->program, "viewport");
  GLint units[GL2D_SLOTS] = {0, 1, 2, 3, 4, 5, 6, 7};
  glUniform1iv(glGetUniformLocation(g->program, "atlas[0]"), GL2D_SLOTS, units);
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &g->max_texture);
  g->mesh.shared = 1;
  GLint samples = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &samples);
  g->mesh.samples = samples < GPU_SAMPLES ? samples : GPU_SAMPLES;
  glGenFramebuffers(1, &g->target);
  glGenTextures(1, &g->canvas);
  glGenVertexArrays(1, &g->vao);
  glGenBuffers(1, &g->buffer);
  glBindVertexArray(g->vao);
  glBindBuffer(GL_ARRAY_BUFFER, g->buffer);
  const GLenum wraps[] = {GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT};
  for (int filter = 0; filter < 2; filter++) {
    glGenSamplers(3, g->samplers[filter]);
    for (int wrap = 0; wrap < 3; wrap++) {
      GLuint sampler = g->samplers[filter][wrap];
      glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER,
                          filter ? GL_LINEAR : GL_NEAREST);
      glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER,
                          filter ? GL_LINEAR : GL_NEAREST);
      glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, wraps[wrap]);
      glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, wraps[wrap]);
    }
  }
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Gl2dVertex), NULL);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Gl2dVertex),
                        (void *)offsetof(Gl2dVertex, vertex.u));
  glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Gl2dVertex),
                        (void *)offsetof(Gl2dVertex, vertex.tint));
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(Gl2dVertex),
                        (void *)offsetof(Gl2dVertex, slot));
  glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(Gl2dVertex),
                        (void *)offsetof(Gl2dVertex, plane));
  for (int i = 0; i <= 5; i++) {
    if (i != 2) {
      glEnableVertexAttribArray(i);
    }
  }
  glDisable(GL_DITHER);
  glEnable(GL_BLEND);
  glEnable(GL_CULL_FACE);
  glFrontFace(GL_CW);
  g->vertices = malloc(GL2D_VERTICES * sizeof(Gl2dVertex));
  fprintf(stderr, "[gpu2d] %s / %s\n", glGetString(GL_RENDERER),
          glGetString(GL_VERSION));
  return g->vertices && glGetError() == GL_NO_ERROR;
}

static Uint32 gl2d_flags(void) {
#ifdef ZIRAN_HOST_X11_DEVICE_H
  if (x11_device_requested()) {
    return SDL_WINDOW_SHOWN;
  }
#endif
  return SDL_WINDOW_SHOWN | SDL_WINDOW_OPENGL;
}

static int gl2d_open(Gl2d *g, SDL_Window *window) {
#ifdef ZIRAN_HOST_X11_DEVICE_H
  if (x11_device_requested()) {
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    if (!SDL_GetWindowWMInfo(window, &wm) || wm.subsystem != SDL_SYSWM_X11) {
      SDL_SetError("ZIRAN_X11_GPU requires an X11 window");
      return 0;
    }
    XSync(wm.info.x11.display, False);
    char message[256];
    g->device = x11_gpu_open(DisplayString(wm.info.x11.display), wm.info.x11.window,
                             message, sizeof message);
    if (!g->device) {
      SDL_SetError("%s", message);
      return 0;
    }
    return gl2d_init(g);
  }
#endif
  g->context = SDL_GL_CreateContext(window);
  if (!g->context) {
    fprintf(stderr, "[gpu2d] context error: %s\n", SDL_GetError());
    return 0;
  }
  SDL_GL_SetSwapInterval(0);
  return gl2d_init(g);
}

static void gl2d_close(Gl2d *g) {
  /* All GL objects belong to the private, unshared window context. */
#ifdef ZIRAN_HOST_X11_DEVICE_H
  x11_gpu_close(g->device);
#endif
  if (g->context) {
    SDL_GL_DeleteContext(g->context);
  }
  gpu_free(&g->mesh);
  free(g->vertices);
  *g = (Gl2d){0};
}

static int gl2d_texture(Gl2d *g, DrawSurface *s, int id, int width, const char *data,
                        size_t size) {
  DrawTexture *old = s->capacity ? *draw_slot(s, id) : NULL;
  GLuint name = 0;
  if (width) {
    if (width < 0 || width > g->max_texture || !data || !size || size % (width * 4u) ||
        size / (width * 4u) > (size_t)g->max_texture) {
      return 0;
    }
    glGenTextures(1, &name);
    glBindTexture(GL_TEXTURE_2D, name);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, size / (width * 4u), 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, data);
    if (glGetError() != GL_NO_ERROR) {
      glDeleteTextures(1, &name);
      return 0;
    }
  }
  if (old) {
    glDeleteTextures(1, &old->gpu_name);
  }
  if (!draw_store_texture(s, id, width, NULL, size, name)) {
    glDeleteTextures(1, &name);
    return 0;
  }
  return 1;
}

static int gl2d_region(DrawSurface *s, int id, int width, const char *data,
                       size_t size) {
  int32_t origin[2];
  DrawTexture *t = draw_region_target(s, id, width, data, size, origin);
  if (!t || !t->gpu_name) {
    return 0;
  }
  glBindTexture(GL_TEXTURE_2D, t->gpu_name);
  glTexSubImage2D(GL_TEXTURE_2D, 0, origin[0], origin[1], width,
                  (size - 8) / (width * 4u), GL_RGBA, GL_UNSIGNED_BYTE, data + 8);
  return glGetError() == GL_NO_ERROR;
}

static int gl2d_canvas(Gl2d *g, DrawSurface *s, int width, int height) {
  if (!draw_dimensions(width, height) || width > g->max_texture ||
      height > g->max_texture) {
    return 0;
  }
  if (s->width == width && s->height == height) {
    return 1;
  }
  glBindTexture(GL_TEXTURE_2D, g->canvas);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               NULL);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, g->target);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->canvas,
                         0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
      glGetError() != GL_NO_ERROR) {
    return 0;
  }
  s->width = width;
  s->height = height;
  glViewport(0, 0, width, height);
  glUseProgram(g->program);
  glUniform2f(g->viewport, width, height);
  return 1;
}

static void gl2d_blend(const DrawState *state) {
  glBlendEquation(GL_FUNC_ADD);
  switch (state->blend) {
  case 1:
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    break;
  case 2:
    glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
    break;
  case 3:
    glBlendFunc(GL_ONE, GL_ONE);
    break;
  case 4:
    glBlendEquation(GL_FUNC_SUBTRACT);
    glBlendFunc(GL_ONE, GL_ONE);
    break;
  case 5:
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    break;
  case 6:
  case 7:
    glBlendEquationSeparate(state->rgb.equation, state->alpha.equation);
    glBlendFuncSeparate(state->rgb.src, state->rgb.dst, state->alpha.src,
                        state->alpha.dst);
    break;
  default:
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    break;
  }
}

static int gl2d_edge(float edge, int limit) {
  return !(edge > 0) ? 0 : edge >= limit ? limit : (int)ceilf(edge);
}

/* Keep the cleared area and every batch inside the same retained region.
 * A client clip may further restrict a batch but never the clear. */
static void gl2d_scissor(Gl2d *g, DrawSurface *s, int clipping) {
  DrawBounds box = g->damage;
  if (!box.right && !clipping) {
    glDisable(GL_SCISSOR_TEST);
    return;
  }
  if (!box.right) {
    box = (DrawBounds){0, 0, s->width, s->height};
  }
  if (clipping) {
    float *c = g->state.clip;
    int x = gl2d_edge(c[0], s->width), y = gl2d_edge(c[1], s->height);
    int right = gl2d_edge(c[0] + c[2], s->width),
        bottom = gl2d_edge(c[1] + c[3], s->height);
    if (x > box.left) {
      box.left = x;
    }
    if (y > box.top) {
      box.top = y;
    }
    if (right < box.right) {
      box.right = right;
    }
    if (bottom < box.bottom) {
      box.bottom = bottom;
    }
  }
  glEnable(GL_SCISSOR_TEST);
  glScissor(box.left, box.top, box.right > box.left ? box.right - box.left : 0,
            box.bottom > box.top ? box.bottom - box.top : 0);
}

static void gl2d_flush(Gl2d *g, DrawSurface *s) {
  if (!g->count) {
    return;
  }
  gl2d_scissor(g, s, g->state.clipping);
  gl2d_blend(&g->state);
  for (int i = 0; i < g->slots; i++) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, g->textures[i]);
    glBindSampler(i, g->filters[i]);
  }
  glUseProgram(g->program);
  glBindVertexArray(g->vao);
  glBindBuffer(GL_ARRAY_BUFFER, g->buffer);
  glBufferData(GL_ARRAY_BUFFER, g->count * sizeof(Gl2dVertex), g->vertices,
               GL_STREAM_DRAW);
  glDrawArrays(g->primitive, 0, g->count);
  g->count = g->slots = 0;
}

static int gl2d_same_batch(const DrawState *a, const DrawState *b) {
  return a->clipping == b->clipping &&
         (!a->clipping || !memcmp(a->clip, b->clip, sizeof a->clip)) &&
         a->blend == b->blend &&
         (a->blend < 6 || (!memcmp(&a->rgb, &b->rgb, sizeof a->rgb) &&
                           !memcmp(&a->alpha, &b->alpha, sizeof a->alpha)));
}

static void gl2d_shape(Gl2d *g, DrawSurface *s, const DrawVertex *v, int count) {
  if (g->damage.right && count != 2) {
    /* Only discard a primitive if all vertices are outside the same edge.
     * The background quad may enclose the entire damage rectangle. */
    unsigned outside = 15;
    for (int i = 0; i < count && outside; i++) {
      outside &= (v[i].x <= g->damage.left) | ((v[i].x >= g->damage.right) << 1) |
                 ((v[i].y <= g->damage.top) << 2) | ((v[i].y >= g->damage.bottom) << 3);
    }
    if (outside) {
      return;
    }
  }
  GLenum primitive = count == 2 ? GL_LINES : GL_TRIANGLES;
  DrawState *state = &s->state;
  if (g->count && (g->count + 6 > GL2D_VERTICES || g->primitive != primitive ||
                   !gl2d_same_batch(&g->state, state))) {
    gl2d_flush(g, s);
  }
  int slot = 0;
  DrawPlane plane = {0};
  if (state->texture && count != 2) {
    GLuint name = state->texture->gpu_name;
    GLuint sampler = g->samplers[!!state->filter][state->wrap == 0   ? 0
                                                  : state->wrap == 2 ? 2
                                                                     : 1];
    int i = 0;
    while (i < g->slots && (name != g->textures[i] || sampler != g->filters[i])) {
      i++;
    }
    if (i == GL2D_SLOTS) {
      gl2d_flush(g, s);
      i = 0;
    }
    if (i == g->slots) {
      g->textures[i] = name;
      g->filters[i] = sampler;
      g->slots++;
    }
    slot = (i + 1) | (state->wrap == 3 ? 16 : 0) | (state->flipped ? 32 : 0);
    if (count == 4) {
      draw_plane(s, v, &plane);
    }
  }
  if (!g->count) {
    g->state = *state;
    g->primitive = primitive;
  }
  const int order[] = {0, 1, 2, 0, 2, 3};
  for (int k = 0; k < (count == 4 ? 6 : count); k++) {
    g->vertices[g->count++] = (Gl2dVertex){v[order[k]], slot, plane};
  }
}

/* Resolve multisampled geometry into a texture in the window context. The
 * mesh pass uses bottom-left coordinates and premultiplied colors. */
static void gl2d_composite(Gl2d *g, DrawSurface *s) {
  glBindFramebuffer(GL_FRAMEBUFFER, g->target);
  glDisable(GL_DEPTH_TEST);
  glFrontFace(GL_CW);
  glEnable(GL_CULL_FACE);
  DrawState saved = s->state;
  DrawTexture layer = {
      .width = s->width, .height = s->height, .gpu_name = g->mesh.texture};
  s->state = (DrawState){.texture = &layer, .blend = 5, .wrap = 1, .flipped = 1};
  DrawColor white = {255, 255, 255, 255};
  DrawVertex quad[] = {{0, 0, 0, 0, white},
                       {0, s->height, 0, 1, white},
                       {s->width, s->height, 1, 1, white},
                       {s->width, 0, 1, 0, white}};
  gl2d_shape(g, s, quad, 4);
  gl2d_flush(g, s);
  s->state = saved;
}

static int gl2d_commands(Gl2d *g, DrawSurface *s, const char *bytes, size_t size) {
  g->damage = (DrawBounds){0};
  if (size && size == s->frame_size && !memcmp(s->frame, bytes, size)) {
    return 1;
  }
  g->shown = 0;
  draw_overlay_bounds(s, bytes, size, s->height / 2, &g->damage);
  s->frame_size = 0;
  g->count = g->slots = 0;
  int cache = 0;
  for (size_t at = 0; at < size;) {
    uint32_t head;
    if (size - at < 4) {
      return 0;
    }
    memcpy(&head, bytes + at, 4);
    at += 4;
    int count = head >> 8, op = head & 255;
    size_t length = op >= DRAW_GPU ? (size_t)count * 4 : draw_payload_words(head) * 4;
    if (length > size - at) {
      return 0;
    }
    if (op >= DRAW_GPU) {
      gl2d_flush(g, s);
      cache = 0;
      if ((op == GPU_BEGIN && g->mesh.open) ||
          ((op == GPU_BEGIN || op == GPU_END) && count)) {
        return 0;
      }
      int32_t *words = malloc(length + 4);
      if (!words) {
        return 0;
      }
      memcpy(words, bytes + at, length);
      int ok = gpu_command(&g->mesh, s, op, words, count);
      free(words);
      if (!ok) {
        return 0;
      }
      if (op == GPU_END) {
        gl2d_composite(g, s);
      }
    } else if (g->mesh.open) {
      return 0;
    } else if (op == DRAW_CLEAR) {
      gl2d_flush(g, s);
      int32_t words[3];
      memcpy(words, bytes + at, sizeof words);
      if (!gl2d_canvas(g, s, words[1], words[2])) {
        return 0;
      }
      gl2d_scissor(g, s, 0);
      const unsigned char *color = (const unsigned char *)(bytes + at);
      glClearColor(color[0] / 255.f, color[1] / 255.f, color[2] / 255.f,
                   color[3] / 255.f);
      glClear(GL_COLOR_BUFFER_BIT);
      cache = at == 4 ? 1 : 0;
    } else if (op == DRAW_STATE) {
      if (!draw_state(s, bytes + at)) {
        return 0;
      }
      if (cache == 1) {
        cache = 2;
      }
    } else if (op == DRAW_SHAPE && count >= 2 && count <= 4 && s->width) {
      if (cache == 1) {
        cache = 0;
      }
      DrawVertex v[4];
      memcpy(v, bytes + at, length);
      gl2d_shape(g, s, v, count);
    } else {
      return 0;
    }
    at += length;
  }
  gl2d_flush(g, s);
  if (glGetError() != GL_NO_ERROR) {
    return 0;
  }
  if (cache == 2 && size <= 65536 * 4) {
    if (size > s->frame_capacity) {
      char *next = realloc(s->frame, size);
      if (!next) {
        return 1;
      }
      s->frame = next;
      s->frame_capacity = size;
    }
    memcpy(s->frame, bytes, size);
    s->frame_size = size;
  }
  return 1;
}

static int gl2d_show(Gl2d *g, DrawSurface *s, SDL_Window *window) {
  if (!s->width || g->mesh.open) {
    return 0;
  }
  if (g->shown) {
    return 1;
  }
  int w, h;
#ifdef ZIRAN_HOST_X11_DEVICE_H
  char message[256];
  if (g->device) {
    SDL_GetWindowSize(window, &w, &h);
    if (!x11_gpu_size(g->device, w, h, message, sizeof message)) {
      fprintf(stderr, "[gpu2d] %s\n", message);
      return 0;
    }
  } else
#endif
  {
    SDL_GL_GetDrawableSize(window, &w, &h);
  }
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glBlitFramebuffer(0, 0, s->width, s->height, 0, h, w, 0, GL_COLOR_BUFFER_BIT,
                    GL_NEAREST);
#ifdef ZIRAN_HOST_X11_DEVICE_H
  if (g->device) {
    if (!x11_gpu_present(g->device, message, sizeof message)) {
      fprintf(stderr, "[gpu2d] %s\n", message);
      glBindFramebuffer(GL_FRAMEBUFFER, g->target);
      return 0;
    }
  } else
#endif
  {
    SDL_GL_SwapWindow(window);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, g->target);
  g->shown = glGetError() == GL_NO_ERROR;
  return g->shown;
}
#endif
