// Run with a private display, from the SDK checkout.
import { build } from "esbuild";
import { chromium } from "playwright-core";
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
const js = await build({
  entryPoints: [fileURLToPath(new URL("../webgpu.ts", import.meta.url))],
  bundle: true,
  write: false,
  globalName: "hostGPU"
});
const browser = await chromium.launch({
  executablePath: process.env.ZIRAN_GPU_CHROMIUM,
  args: [
    "--enable-unsafe-webgpu",
    "--enable-features=Vulkan",
    "--use-angle=vulkan",
    "--disable-dev-shm-usage"
  ]
});
try {
  const page = await browser.newPage();
  await page.route("http://localhost/", (route) =>
    route.fulfill({
      contentType: "text/html",
      body: '<canvas width="8" height="8"></canvas>'
    })
  );
  await page.goto("http://localhost/");
  await page.addScriptTag({ content: js.outputFiles[0].text });
  const result = await page.evaluate(async () => {
    const device = await hostGPU.requestGPU();
    const canvas = document.querySelector("canvas");
    const errors = [];
    const gpu = hostGPU.gpuWindow(canvas, device, (e) => errors.push(e));
    device.pushErrorScope("validation");
    function send(op, x, y, u) {
      if (!gpu.submit(op, x, y, new Uint8Array(u.buffer))) throw Error(op);
    }
    send("drawTexture", 1, 1, new Uint32Array([0xff0000ff]));
    send("drawTextureRegion", 1, 1, new Uint32Array([0, 0, 0xff00ff00]));
    const state = new Uint32Array([
      1, 0xff000000, 8, 8, 2, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0
    ]);
    new Float32Array(state.buffer).set([2, 2, 4, 4], 14);
    send("drawRun", 0, 0, state);
    const quad = new Uint32Array(21);
    quad[0] = 3 | (4 << 8);
    for (const [i, [x, y]] of [
      [0, 0],
      [0, 8],
      [8, 8],
      [8, 0]
    ].entries()) {
      new Float32Array(quad.buffer).set([x, y, 0, 0], 1 + i * 5);
      quad[5 + i * 5] = 0xffffffff;
    }
    send("drawRun", 1, 0, quad);
    const ctx = document.createElement("canvas").getContext("2d");
    ctx.drawImage(canvas, 0, 0);
    const pixel = (x, y) => Array.from(ctx.getImageData(x, y, 1, 1).data);
    const pixels = [pixel(0, 0), pixel(4, 4)];
    await device.queue.onSubmittedWorkDone();
    const error = await device.popErrorScope();
    if (error) errors.push(error.message);
    gpu.dispose();
    device.destroy();
    return {
      errors,
      pixels,
      description: [
        device.adapterInfo.vendor,
        device.adapterInfo.architecture,
        device.adapterInfo.isFallbackAdapter
      ]
    };
  });
  console.log(result);
  assert.deepEqual(result.errors, []); // Browser canvas privacy protection can perturb the low bits of readback.
  for (const [i, value] of [0, 0, 0, 255, 0, 255, 0, 255].entries())
    assert.ok(Math.abs(result.pixels.flat()[i] - value) <= 1);
} finally {
  await browser.close();
}
