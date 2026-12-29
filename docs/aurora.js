(() => {
  'use strict';

  const canvas = document.querySelector('[data-aurora]');
  if (!canvas) return;

  const root = document.documentElement;
  const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)');

  const gl = canvas.getContext('webgl2', {
    alpha: false,
    antialias: false,
    depth: false,
    stencil: false,
    powerPreference: 'low-power',
  });
  if (!gl) return;

  const VERTEX = `#version 300 es
precision highp float;

out vec2 vUv;

const vec2 POS[3] = vec2[3](
  vec2(-1.0, -1.0),
  vec2( 3.0, -1.0),
  vec2(-1.0,  3.0)
);

void main() {
  vec2 p = POS[gl_VertexID];
  vUv = p * 0.5 + 0.5;
  gl_Position = vec4(p, 0.0, 1.0);
}`;

  const FRAGMENT = `#version 300 es
precision highp float;

in vec2 vUv;
out vec4 outColor;

uniform vec2 uRes;
uniform float uTime;
uniform float uScroll;
uniform float uVel;
uniform float uFrost;
uniform vec3 uColA;
uniform vec3 uColB;
uniform vec3 uColC;

float bayer4(vec2 p) {
  int x = int(mod(floor(p.x), 4.0));
  int y = int(mod(floor(p.y), 4.0));
  int idx = y * 4 + x;
  const float M[16] = float[16](
     0.0,  8.0,  2.0, 10.0,
    12.0,  4.0, 14.0,  6.0,
     3.0, 11.0,  1.0,  9.0,
    15.0,  7.0, 13.0,  5.0
  );
  return (M[idx] + 0.5) / 16.0;
}

float hash21(vec2 p) {
  p = fract(p * vec2(123.34, 345.45));
  p += dot(p, p + 34.345);
  return fract(p.x * p.y);
}

// Flowing ribbons behind the hero.
float ribbons(vec2 p, float t, float sc) {
  float ang = -0.09 + sin(sc * 3.1) * 0.10;
  float ca = cos(ang);
  float sa = sin(ang);
  vec2 q = mat2(ca, -sa, sa, ca) * p;
  q.y += q.x * q.x * (0.16 - 0.30 * sc) - 0.055;

  float acc = 0.0;
  for (int i = 0; i < 4; i++) {
    float fi = float(i);
    float freq = 1.7 + fi * 0.42 + sc * 0.4;
    float speed = (0.34 + fi * 0.09) * (mod(fi, 2.0) < 0.5 ? 1.0 : -1.0);
    float phase = fi * 1.41 + sc * (2.3 + fi * 0.5);
    float wave = sin(q.x * freq + t * speed + phase) * (0.095 + 0.022 * sin(t * 0.42 + fi))
               + cos(q.x * freq * 1.6 - t * speed * 0.6 + sc * 3.0) * 0.035;
    float d = abs(q.y - wave - (fi - 1.5) * 0.082);
    float core = exp(-d * 23.0);
    float halo = exp(-d * 4.6) * 0.30;
    float shimmer = 0.66 + 0.34 * sin(q.x * (6.4 + fi * 1.7) - t * (1.15 + fi * 0.2) + fi * 2.1);
    acc += (core + halo) * shimmer * (0.31 - fi * 0.026);
  }
  return acc;
}

// Braided strands for the middle of the page.
float helix(vec2 p, float t, float sc) {
  float rot = 0.20 - sc * 0.42;
  float ca = cos(rot);
  float sa = sin(rot);
  vec2 q = mat2(ca, -sa, sa, ca) * p;

  float acc = 0.0;
  for (int i = 0; i < 4; i++) {
    float fi = float(i);
    float dir = mod(fi, 2.0) < 0.5 ? 1.0 : -1.0;
    float freq = 2.3 + fi * 0.4;
    float amp = 0.145 + 0.04 * sin(t * 0.5 + fi);
    float y = sin(q.x * freq + t * 0.5 * dir + fi * 1.6 + sc * 4.0) * amp
            + cos(q.x * freq * 0.7 - t * 0.38 * dir + fi * 2.1) * 0.07;
    float d = abs(q.y - y * 0.8);
    float core = exp(-d * 19.0);
    float halo = exp(-d * 4.6) * 0.25;
    float pulse = 0.64 + 0.36 * cos(q.x * 8.2 - t * 1.5 * dir + fi);
    acc += (core + halo) * pulse * 0.29;
  }

  float strings = sin((q.x * 2.6 + q.y * 5.4) * 3.0 - t * 1.05 + sc * 5.0);
  acc += smoothstep(0.62, 1.0, strings) * exp(-length(q * vec2(0.72, 1.4)) * 2.6) * 0.22;
  return acc;
}

// Glow arcs rising from the bottom of the page.
float arcs(vec2 p, float t, float sc) {
  vec2 c = vec2(sin(t * 0.17 + sc * 2.4) * 0.20, -0.46 + sc * 0.10);
  vec2 d = p - c;
  float r = length(d * vec2(0.68, 1.13));
  float a = atan(d.y, d.x);

  float acc = 0.0;
  for (int i = 0; i < 4; i++) {
    float fi = float(i);
    float radius = 0.40 + fi * 0.145 + sin(a * (2.0 + fi) + t * (0.40 - fi * 0.05) + sc * 3.0) * 0.045;
    float dist = abs(r - radius);
    float core = exp(-dist * 21.0);
    float halo = exp(-dist * 5.4) * 0.26;
    float shimmer = 0.64 + 0.36 * sin(a * (5.0 + fi * 2.0) - t * 0.95 + fi * 1.6);
    acc += (core + halo) * shimmer * 0.28;
  }
  return acc;
}

float scene(vec2 uv, float t, float sc) {
  vec2 p = uv - 0.5;
  p.x *= uRes.x / max(uRes.y, 1.0);

  float mHel = smoothstep(0.14, 0.46, sc) * (1.0 - smoothstep(0.62, 0.92, sc));
  float mAur = smoothstep(0.58, 0.94, sc);
  float mRib = max(0.0, 1.0 - mHel - mAur);

  float total = ribbons(p, t, sc) * mRib + helix(p, t, sc) * mHel + arcs(p, t, sc) * mAur;
  return clamp(total, 0.0, 1.45);
}

vec3 palette(float x, float sc) {
  vec3 c = mix(uColA, uColB, smoothstep(0.06, 0.55, x));
  c = mix(c, uColC, smoothstep(0.55, 1.0, x) * 0.8);
  c = mix(c, uColC, smoothstep(0.35, 1.0, sc) * 0.35);
  return c;
}

// Sparse pixel sparks: plus signs, crosses and dots drifting up as embers or down as snow.
float sparks(vec2 fc, float t, float frost) {
  vec2 cell = vec2(17.0);
  float vdir = mix(1.0, -1.0, frost);
  vec2 drift = vec2(sin(t * 0.11) * 3.0, vdir * t * mix(0.9, 2.0, frost));
  vec2 p = (fc - drift) / cell;
  vec2 g = floor(p);
  vec2 l = fract(p) - 0.5;

  float r1 = hash21(g + 4.7);
  float r2 = hash21(g * 1.37 + 9.1);
  float present = step(0.90, r1);
  float size = mix(0.10, 0.22, r2);
  float thick = 0.055;

  vec2 lc = vec2(l.x + l.y, l.x - l.y) * 0.7071;
  float plus = max(step(abs(l.x), thick) * step(abs(l.y), size), step(abs(l.y), thick) * step(abs(l.x), size));
  float cross = max(step(abs(lc.x), thick) * step(abs(lc.y), size), step(abs(lc.y), thick) * step(abs(lc.x), size));
  float dotMark = step(length(l), 0.085 + 0.06 * r2);
  float shape = r2 < 0.42 ? plus : (r2 < 0.72 ? cross : dotMark);

  float twinkle = 0.55 + 0.45 * sin(t * (0.7 + r2 * 1.3) + r1 * 45.0);
  return shape * present * twinkle * mix(0.10, 0.30, fract(r2 * 5.0));
}

void main() {
  vec2 uv = vUv;
  float t = uTime;
  float sc = uScroll;

  float aberr = 0.0035 + min(uVel, 1.0) * 0.006;
  float lR = scene(uv + vec2(aberr, 0.0), t, sc);
  float lG = scene(uv, t, sc);
  float lB = scene(uv - vec2(aberr, 0.0), t, sc);
  float lum = (lR + lG + lB) / 3.0;

  float vMask = smoothstep(0.0, 0.24, uv.y) * smoothstep(1.0, 0.74, uv.y);
  float sideMask = 0.68 + 0.32 * sin(uv.x * 3.14159);
  float fade = mix(0.92, 0.60, smoothstep(0.05, 0.32, sc));
  float energy = lum * vMask * sideMask * fade;

  float b = bayer4(gl_FragCoord.xy);
  float level = floor(clamp(energy, 0.0, 1.2) * 4.0 + b) / 4.0;

  vec3 base = palette(uv.x, sc);
  vec3 chroma = vec3(
    base.r * (0.86 + 0.28 * lR),
    base.g * (0.86 + 0.28 * lG),
    base.b * (0.86 + 0.28 * lB)
  );
  vec3 glow = chroma * level * 0.85 + base * pow(clamp(energy, 0.0, 1.0), 1.8) * 0.24;

  float spark = sparks(gl_FragCoord.xy, t, uFrost);
  vec3 sparkCol = mix(vec3(0.84, 0.80, 0.78), vec3(0.80, 0.92, 1.0), uFrost);
  vec3 col = clamp(glow + sparkCol * spark, 0.0, 1.0);

  outColor = vec4(col, 1.0);
}`;

  const EMBER = [
    [0.94, 0.24, 0.20],
    [1.0, 0.46, 0.26],
    [0.88, 0.20, 0.52],
  ];
  const FROST = [
    [0.18, 0.66, 0.96],
    [0.34, 0.48, 0.98],
    [0.58, 0.82, 1.0],
  ];

  const compile = (type, source) => {
    const shader = gl.createShader(type);
    if (!shader) return null;

    gl.shaderSource(shader, source);
    gl.compileShader(shader);

    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      gl.deleteShader(shader);
      return null;
    }
    return shader;
  };

  const vertexShader = compile(gl.VERTEX_SHADER, VERTEX);
  const fragmentShader = compile(gl.FRAGMENT_SHADER, FRAGMENT);
  if (!vertexShader || !fragmentShader) return;

  const program = gl.createProgram();
  if (!program) return;

  gl.attachShader(program, vertexShader);
  gl.attachShader(program, fragmentShader);
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    gl.deleteProgram(program);
    return;
  }

  gl.useProgram(program);

  const uniform = (name) => gl.getUniformLocation(program, name);
  const uniforms = {
    res: uniform('uRes'),
    time: uniform('uTime'),
    scroll: uniform('uScroll'),
    vel: uniform('uVel'),
    frost: uniform('uFrost'),
    colA: uniform('uColA'),
    colB: uniform('uColB'),
    colC: uniform('uColC'),
  };

  const colors = {
    a: new Float32Array(3),
    b: new Float32Array(3),
    c: new Float32Array(3),
  };

  let width = 0;
  let height = 0;
  let frame = null;
  let lastPaint = 0;
  let time = 6.2;
  let scroll = 0;
  let scrollTarget = 0;
  let scrollVel = 0;
  let frost = root.classList.contains('theme-ny') ? 1 : 0;

  const readScroll = () => {
    const span = document.documentElement.scrollHeight - window.innerHeight;
    scrollTarget = span > 0 ? Math.min(1, Math.max(0, window.scrollY / span)) : 0;
  };

  const resize = () => {
    const vw = window.innerWidth;
    const vh = window.innerHeight;
    const k = vw <= 760 ? 0.36 : 0.42;
    const w = Math.max(200, Math.min(760, Math.round(vw * k)));
    const h = Math.max(150, Math.min(480, Math.round(vh * k)));

    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
    width = w;
    height = h;

    gl.viewport(0, 0, width, height);
    gl.uniform2f(uniforms.res, width, height);
  };

  const paint = () => {
    const f = frost * frost * (3 - 2 * frost);
    for (let i = 0; i < 3; i += 1) {
      colors.a[i] = EMBER[0][i] + (FROST[0][i] - EMBER[0][i]) * f;
      colors.b[i] = EMBER[1][i] + (FROST[1][i] - EMBER[1][i]) * f;
      colors.c[i] = EMBER[2][i] + (FROST[2][i] - EMBER[2][i]) * f;
    }

    gl.uniform1f(uniforms.time, time);
    gl.uniform1f(uniforms.scroll, scroll);
    gl.uniform1f(uniforms.vel, scrollVel);
    gl.uniform1f(uniforms.frost, f);
    gl.uniform3fv(uniforms.colA, colors.a);
    gl.uniform3fv(uniforms.colB, colors.b);
    gl.uniform3fv(uniforms.colC, colors.c);
    gl.drawArrays(gl.TRIANGLES, 0, 3);

    if (!canvas.classList.contains('is-ready')) canvas.classList.add('is-ready');
  };

  const paintStill = () => {
    scroll = scrollTarget;
    scrollVel = 0;
    paint();
  };

  const tick = (now) => {
    if (frame === null) return;
    frame = window.requestAnimationFrame(tick);

    if (now - lastPaint < 32) return;
    const dt = lastPaint ? Math.min(0.05, (now - lastPaint) / 1000) : 0.033;
    lastPaint = now;

    time += dt;

    const previous = scroll;
    scroll += (scrollTarget - scroll) * Math.min(1, dt * 5);
    const velocity = dt > 0 ? ((scroll - previous) / dt) * 2 : 0;
    scrollVel += (velocity - scrollVel) * Math.min(1, dt * 6);

    const frostTarget = root.classList.contains('theme-ny') ? 1 : 0;
    frost += (frostTarget - frost) * Math.min(1, dt * 3.5);

    paint();
  };

  const stop = () => {
    if (frame !== null) {
      window.cancelAnimationFrame(frame);
      frame = null;
    }
    lastPaint = 0;
  };

  const start = () => {
    if (frame !== null || reduceMotion.matches || document.hidden) return;
    readScroll();
    scroll = scrollTarget;
    lastPaint = 0;
    frame = window.requestAnimationFrame(tick);
  };

  resize();
  readScroll();
  scroll = scrollTarget;
  frost = root.classList.contains('theme-ny') ? 1 : 0;
  paintStill();

  if (!reduceMotion.matches) start();

  window.addEventListener('scroll', readScroll, { passive: true });

  window.addEventListener('resize', () => {
    resize();
    if (frame === null) paintStill();
  });

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) stop();
    else start();
  });

  const onMotionChange = () => {
    if (reduceMotion.matches) {
      stop();
      paintStill();
    } else {
      start();
    }
  };

  if (typeof reduceMotion.addEventListener === 'function') {
    reduceMotion.addEventListener('change', onMotionChange);
  } else if (typeof reduceMotion.addListener === 'function') {
    reduceMotion.addListener(onMotionChange);
  }

  new MutationObserver(() => {
    if (reduceMotion.matches) paintStill();
  }).observe(root, { attributes: true, attributeFilter: ['class'] });

  canvas.addEventListener('webglcontextlost', (event) => {
    event.preventDefault();
    stop();
    canvas.classList.remove('is-ready');
  });
})();
