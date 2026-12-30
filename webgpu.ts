// Browser device for the GPU2D command stream in raylib/remote.h and gpu.h.
// Keep partial submissions in a persistent attachment. The swap texture is
// owned by the browser and is valid only until the end of the current frame.
const sprite = `
struct Vertex {
  @builtin(position) position: vec4f,
  @location(0) uv: vec2f,
  @location(1) color: vec4f,
}
@vertex fn vertex(@location(0) p: vec2f, @location(1) uv: vec2f,
                  @location(2) color: vec4f) -> Vertex {
  return Vertex(vec4f(p,0,1),uv,color);
}
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var filtering: sampler;
@fragment fn fragment(v: Vertex) -> @location(0) vec4f {
  return textureSample(image,filtering,v.uv)*v.color;
}`;

type Texture = { image: GPUTexture; groups: Map<number, GPUBindGroup> };
type Mesh = { buffer: GPUBuffer; vertices: number; indices: number; mask: number };
type Program = {
  vertex: GPUShaderModule;
  fragment: GPUShaderModule;
  uniforms: Map<string, number>;
  pipelines: Map<number, GPURenderPipeline>;
};
const strides = [12, 8, 12, 4];
const formats: GPUVertexFormat[] = ["float32x3", "float32x2", "float32x3", "unorm8x4"];
const order = [0, 1, 2, 0, 2, 3];
const decoder = new TextDecoder();

function nameOf(bytes: Uint8Array) {
  const end = bytes.indexOf(0);
  return decoder.decode(end < 0 ? bytes : bytes.subarray(0, end));
}

function blend(mode: number, rgb: number, eq: number, alpha: number): GPUBlendState {
  const factors: Record<number, GPUBlendFactor> = {
    0: "zero",
    1: "one",
    768: "src",
    769: "one-minus-src",
    770: "src-alpha",
    771: "one-minus-src-alpha",
    772: "dst-alpha",
    773: "one-minus-dst-alpha",
    774: "dst",
    775: "one-minus-dst",
    776: "src-alpha-saturated",
    32769: "constant",
    32770: "one-minus-constant"
  };
  const equations: Record<number, GPUBlendOperation> = {
    32774: "add",
    32775: "min",
    32776: "max",
    32778: "subtract",
    32779: "reverse-subtract"
  };
  function channel(pair: number, code: number): GPUBlendComponent {
    const operation = equations[code];
    if (!operation || !factors[pair & 65535] || !factors[pair >>> 16]) {
      throw Error("Invalid blend function");
    }
    if (operation === "min" || operation === "max") {
      return { operation, srcFactor: "one", dstFactor: "one" };
    }
    return {
      srcFactor: factors[pair & 65535],
      dstFactor: factors[pair >>> 16],
      operation
    };
  }
  if (mode >= 6) {
    return { color: channel(rgb, eq & 65535), alpha: channel(alpha, eq >>> 16) };
  }
  const color = channel(
    [770, 770, 774, 1, 1, 1][mode] | ([771, 1, 771, 1, 1, 771][mode] << 16),
    mode === 4 ? 32778 : 32774
  );
  return { color, alpha: color };
}

export async function requestGPU() {
  const adapter = await navigator.gpu?.requestAdapter({
    powerPreference: "high-performance"
  });
  if (!adapter) {
    throw Error(
      "WebGPU is unavailable. Enable hardware acceleration in a WebGPU browser and use HTTPS."
    );
  }
  return adapter.requestDevice({
    requiredLimits: { maxTextureDimension2D: adapter.limits.maxTextureDimension2D }
  });
}

export function gpuWindow(
  canvas: HTMLCanvasElement,
  device: GPUDevice,
  fail: (message: string) => void
) {
  const context = canvas.getContext("webgpu");
  if (!context) {
    throw Error("Cannot open a WebGPU canvas");
  }
  const format = navigator.gpu.getPreferredCanvasFormat();
  context.configure({
    device,
    format,
    usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.RENDER_ATTACHMENT
  });
  const textures = new Map<number, Texture>(),
    meshes = new Map<number, Mesh>(),
    programs = new Map<number, Program>();
  const samplers = new Map<number, GPUSampler>(),
    pipelines = new Map<string, GPURenderPipeline>();
  const shader = device.createShaderModule({ code: sprite });
  const bindings = device.createBindGroupLayout({
    entries: [
      { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: {} },
      { binding: 1, visibility: GPUShaderStage.FRAGMENT, sampler: {} }
    ]
  });
  const layout = device.createPipelineLayout({ bindGroupLayouts: [bindings] });
  const state = new Uint32Array(15),
    clip = new Float32Array(state.buffer, 36, 4);
  let target: GPUTexture | undefined,
    depth: GPUTexture | undefined,
    vertices: GPUBuffer | undefined;
  let staging = new Uint32Array(0),
    meshOpen = false,
    clearDepth = false,
    stopped = false;
  const uniforms = new Map<number, Map<number, Uint8Array<ArrayBuffer>>>();
  function error(message: string) {
    if (!stopped) {
      stopped = true;
      fail(message);
    }
  }
  const invalid = (event: GPUUncapturedErrorEvent) => error(event.error.message);
  device.addEventListener("uncapturederror", invalid);
  device.lost.then((info) =>
    error("WebGPU device lost. Reload the page. " + info.message)
  );
  function texture(
    id: number,
    width: number,
    bytes: Uint8Array<ArrayBuffer>,
    region = false
  ) {
    let t = textures.get(id);
    if (!width && !region) {
      t?.image.destroy();
      textures.delete(id);
      return true;
    }
    const offset = region ? 8 : 0;
    const height = (bytes.length - offset) / (4 * width);
    if (
      width < 1 ||
      !Number.isInteger(height) ||
      height < 1 ||
      Math.max(width, height) > device.limits.maxTextureDimension2D
    ) {
      return false;
    }
    if (!region) {
      t?.image.destroy();
      t = {
        image: device.createTexture({
          size: [width, height],
          format: "rgba8unorm",
          usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.TEXTURE_BINDING
        }),
        groups: new Map()
      };
      textures.set(id, t);
    }
    const [x, y] = region ? new Uint32Array(bytes.buffer, bytes.byteOffset, 2) : [0, 0];
    if (!t || x + width > t.image.width || y + height > t.image.height) {
      return false;
    }
    device.queue.writeTexture(
      { texture: t.image, origin: [x, y] },
      bytes,
      { offset, bytesPerRow: width * 4 },
      [width, height]
    );
    return true;
  }
  texture(0, 1, new Uint8Array([255, 255, 255, 255]));
  function group(id: number) {
    const t = textures.get(id);
    if (!t) {
      throw Error("Missing GPU texture " + id);
    }
    const key = id ? state[2] * 4 + state[3] : 1;
    let value = t.groups.get(key);
    if (!value) {
      let sampler = samplers.get(key);
      if (!sampler) {
        const mode: GPUAddressMode =
          key % 4 === 0 ? "repeat" : key % 4 === 2 ? "mirror-repeat" : "clamp-to-edge";
        const filter = key >= 4 ? "linear" : "nearest";
        sampler = device.createSampler({
          addressModeU: mode,
          addressModeV: mode,
          minFilter: filter,
          magFilter: filter
        });
        samplers.set(key, sampler);
      }
      value = device.createBindGroup({
        layout: bindings,
        entries: [
          { binding: 0, resource: t.image.createView() },
          { binding: 1, resource: sampler }
        ]
      });
      t.groups.set(key, value);
    }
    return value;
  }
  function pipeline(lines: boolean) {
    const key = `${lines}/${state[1]}/${state[5]}/${state[6]}/${state[7]}`;
    let p = pipelines.get(key);
    if (!p) {
      p = device.createRenderPipeline({
        layout,
        vertex: {
          module: shader,
          buffers: [
            {
              arrayStride: 20,
              attributes: [
                { shaderLocation: 0, offset: 0, format: "float32x2" },
                { shaderLocation: 1, offset: 8, format: "float32x2" },
                { shaderLocation: 2, offset: 16, format: "unorm8x4" }
              ]
            }
          ]
        },
        primitive: { topology: lines ? "line-list" : "triangle-list" },
        fragment: {
          module: shader,
          targets: [{ format, blend: blend(state[1], state[5], state[6], state[7]) }]
        }
      });
      pipelines.set(key, p);
    }
    return p;
  }
  function mesh(id: number, bytes: Uint8Array<ArrayBuffer>) {
    meshes.get(id)?.buffer.destroy();
    meshes.delete(id);
    if (!bytes.length) {
      return true;
    }
    if (bytes.length < 12) {
      return false;
    }
    const [vertices, indices, mask] = new Uint32Array(
      bytes.buffer,
      bytes.byteOffset,
      3
    );
    const stride = strides.reduce((sum, n, i) => sum + ((mask >> i) & 1) * n, 0);
    if (
      !vertices ||
      !(mask & 1) ||
      mask > 15 ||
      bytes.length !== 12 + vertices * stride + indices * 2
    ) {
      return false;
    }
    const buffer = device.createBuffer({
      size: Math.ceil(bytes.length / 4) * 4,
      usage: GPUBufferUsage.INDEX | GPUBufferUsage.VERTEX,
      mappedAtCreation: true
    });
    new Uint8Array(buffer.getMappedRange()).set(bytes);
    buffer.unmap();
    meshes.set(id, { vertices, indices, mask, buffer });
    return true;
  }
  function program(id: number, bytes: Uint8Array) {
    programs.delete(id);
    uniforms.delete(id);
    if (!bytes.length) {
      return true;
    }
    const split = bytes.indexOf(0);
    if (split < 1) {
      return false;
    }
    const vs = nameOf(bytes),
      fs = nameOf(bytes.subarray(split + 1));
    if (!vs.includes("@vertex") || !fs.includes("@fragment")) {
      return false;
    }
    const names = new Map<string, number>();
    for (const m of (vs + "\n" + fs).matchAll(
      /@binding\((\d+)\)\s*var<uniform>\s+(\w+)/g
    )) {
      names.set(m[2], Number(m[1]));
    }
    programs.set(id, {
      vertex: device.createShaderModule({ code: vs }),
      fragment: device.createShaderModule({ code: fs }),
      uniforms: names,
      pipelines: new Map()
    });
    uniforms.set(id, new Map());
    return true;
  }
  function run(bytes: Uint8Array<ArrayBuffer>, show: boolean) {
    if (bytes.length % 4) {
      return false;
    }
    const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.length / 4),
      f = new Float32Array(words.buffer, words.byteOffset, words.length);
    if (staging.length < words.length * 1.5) {
      staging = new Uint32Array(Math.max(4096, Math.ceil(words.length * 1.5)));
      vertices?.destroy();
      vertices = device.createBuffer({
        size: staging.byteLength,
        usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST
      });
    }
    const positions = new Float32Array(staging.buffer);
    const encoder = device.createCommandEncoder();
    let pass: GPURenderPassEncoder | undefined,
      first = 0,
      used = 0,
      lines = false;
    const temporary: GPUBuffer[] = [];
    function flush() {
      if (first === used) {
        return;
      }
      if (!pass || !target || !vertices) {
        throw Error("Missing GPU drawing surface");
      }
      const w = target.width,
        h = target.height;
      const edge = (x: number, max: number) => Math.min(max, Math.max(0, Math.ceil(x)));
      const x = state[8] ? edge(clip[0], w) : 0,
        y = state[8] ? edge(clip[1], h) : 0;
      const right = state[8] ? edge(clip[0] + clip[2], w) : w,
        bottom = state[8] ? edge(clip[1] + clip[3], h) : h;
      if (right > x && bottom > y) {
        pass.setScissorRect(x, y, right - x, bottom - y);
        pass.setPipeline(pipeline(lines));
        pass.setBindGroup(0, group(lines ? 0 : state[0]));
        pass.setVertexBuffer(0, vertices);
        pass.draw((used - first) / 5, 1, first / 5);
      }
      first = used;
    }
    function begin(clear?: number) {
      if (!target) {
        throw Error("Draw before clear");
      }
      if (meshOpen && !depth) {
        depth = device.createTexture({
          size: [target.width, target.height],
          format: "depth24plus",
          usage: GPUTextureUsage.RENDER_ATTACHMENT
        });
      }
      const c = clear ?? 0;
      pass = encoder.beginRenderPass({
        colorAttachments: [
          {
            view: target.createView(),
            loadOp: clear === undefined ? "load" : "clear",
            storeOp: "store",
            clearValue: [
              (c & 255) / 255,
              ((c >>> 8) & 255) / 255,
              ((c >>> 16) & 255) / 255,
              (c >>> 24) / 255
            ]
          }
        ],
        depthStencilAttachment: meshOpen
          ? {
              view: depth!.createView(),
              depthLoadOp: clearDepth ? "clear" : "load",
              depthClearValue: 1,
              depthStoreOp: "store"
            }
          : undefined
      });
      clearDepth = false;
      return pass;
    }
    for (let i = 0; i < words.length;) {
      const head = words[i++],
        op = head & 255,
        n = head >>> 8;
      const length = op === 1 ? 3 : op === 2 ? 15 : op === 3 ? n * 5 : n;
      if (i + length > words.length || (meshOpen && op < 4)) {
        return false;
      }
      if (op !== 3 || lines !== (n === 2)) {
        flush();
      }
      if (op === 1) {
        pass?.end();
        pass = undefined;
        const width = words[i + 1],
          height = words[i + 2];
        if (
          !width ||
          !height ||
          Math.max(width, height) > device.limits.maxTextureDimension2D
        ) {
          return false;
        }
        if (target?.width !== width || target.height !== height) {
          target?.destroy();
          depth?.destroy();
          depth = undefined;
          target = device.createTexture({
            size: [width, height],
            format,
            usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC
          });
        }
        pass = begin(words[i]);
      } else if (op === 2) {
        state.set(words.subarray(i, i + 15));
      } else if (op === 3 && n >= 2 && n <= 4 && target) {
        pass ??= begin();
        lines = n === 2;
        const sx = 2 / target.width,
          sy = 2 / target.height;
        for (let k = 0; k < (n === 4 ? 6 : n); k++) {
          const j = i + order[k] * 5;
          positions[used++] = f[j] * sx - 1;
          positions[used++] = 1 - f[j + 1] * sy;
          const u = f[j + 2],
            v = f[j + 3],
            mirror = state[3] === 3;
          positions[used++] = mirror ? Math.abs(u) : u;
          const t = mirror ? Math.abs(v) : v;
          positions[used++] = state[4] ? 1 - t : t;
          staging[used++] = words[j + 4];
        }
      } else if ((op === 4 || op === 5) && !n && meshOpen === (op === 5)) {
        pass?.end();
        pass = undefined;
        meshOpen = op === 4;
        clearDepth = meshOpen;
      } else if (op === 7 && n >= 5) {
        const id = words[i],
          start = i + 4 + words[i + 3];
        if (start >= i + n) {
          return false;
        }
        const name = nameOf(bytes.subarray((i + 4) * 4, start * 4));
        const binding = programs.get(id)?.uniforms.get(name);
        if (binding === undefined) {
          return false;
        }
        uniforms.get(id)!.set(binding, bytes.slice(start * 4, (i + n) * 4));
      } else if (op === 6 && meshOpen && n === 7) {
        const id = words[i],
          p = programs.get(id),
          m = meshes.get(words[i + 1]);
        if (!p || !m || words[i + 2]) {
          return false;
        }
        pass ??= begin();
        let pipeline = p.pipelines.get(m.mask);
        if (!pipeline) {
          const buffers: GPUVertexBufferLayout[] = [];
          strides.forEach((arrayStride, j) => {
            if (m.mask & (1 << j)) {
              buffers.push({
                arrayStride,
                attributes: [{ shaderLocation: j, format: formats[j], offset: 0 }]
              });
            }
          });
          pipeline = device.createRenderPipeline({
            layout: "auto",
            vertex: { module: p.vertex, buffers },
            fragment: { module: p.fragment, targets: [{ format }] },
            depthStencil: {
              format: "depth24plus",
              depthWriteEnabled: true,
              depthCompare: "less-equal"
            }
          });
          p.pipelines.set(m.mask, pipeline);
        }
        pass.setPipeline(pipeline);
        const entries: GPUBindGroupEntry[] = [];
        for (const [binding, data] of uniforms.get(id)!) {
          const buffer = device.createBuffer({
            size: Math.ceil(data.length / 16) * 16,
            usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST
          });
          temporary.push(buffer);
          device.queue.writeBuffer(buffer, 0, data);
          entries.push({ binding, resource: { buffer } });
        }
        if (entries.length) {
          pass.setBindGroup(
            0,
            device.createBindGroup({ layout: pipeline.getBindGroupLayout(0), entries })
          );
        }
        let offset = 12,
          slot = 0;
        for (let j = 0; j < 4; j++) {
          if (m.mask & (1 << j)) {
            pass.setVertexBuffer(slot++, m.buffer, offset);
            offset += strides[j] * m.vertices;
          }
        }
        if (m.indices) {
          pass.setIndexBuffer(m.buffer, "uint16", offset);
          pass.drawIndexed(m.indices);
        } else {
          pass.draw(m.vertices);
        }
      } else {
        return false;
      }
      i += length;
    }
    flush();
    pass?.end();
    if (used) {
      device.queue.writeBuffer(vertices!, 0, staging.buffer, 0, used * 4);
    }
    if (show) {
      if (!target || meshOpen) {
        return false;
      }
      if (canvas.width !== target.width) {
        canvas.width = target.width;
      }
      if (canvas.height !== target.height) {
        canvas.height = target.height;
      }
      encoder.copyTextureToTexture(
        { texture: target },
        { texture: context!.getCurrentTexture() },
        [target.width, target.height]
      );
    }
    device.queue.submit([encoder.finish()]);
    for (const buffer of temporary) {
      buffer.destroy();
    }
    return true;
  }
  return {
    submit(op: string, x: number, y: number, data: Uint8Array<ArrayBuffer>) {
      if (stopped) {
        return false;
      }
      try {
        switch (op) {
          case "drawTexture":
            return texture(x, y, data);
          case "drawTextureRegion":
            return texture(x, y, data, true);
          case "gpuProgram":
            return program(x, data);
          case "gpuName":
            return programs.get(x)?.uniforms.has(nameOf(data)) ?? false;
          case "gpuMesh":
            return mesh(x, data);
          case "drawRun":
            return run(data, !!x);
          default:
            return false;
        }
      } catch (e) {
        error(String(e));
        return false;
      }
    },
    dispose() {
      stopped = true;
      device.removeEventListener("uncapturederror", invalid);
      context.unconfigure();
      target?.destroy();
      depth?.destroy();
      vertices?.destroy();
      for (const t of textures.values()) {
        t.image.destroy();
      }
      for (const m of meshes.values()) {
        m.buffer.destroy();
      }
    }
  };
}
