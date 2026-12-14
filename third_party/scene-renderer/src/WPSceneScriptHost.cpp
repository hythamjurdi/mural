#include "WPSceneScriptHost.hpp"

#include <chrono>
#include <atomic>
#include <mutex>
#include <cmath>
#include <functional>
#include <map>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <unordered_set>

#include <Eigen/Dense>

extern "C" {
#include <quickjs.h>
}

#include "Scene/SceneNode.h"
#include "Utils/Logging.h"
#include "WPUserProperties.hpp"

using namespace wallpaper;

namespace
{
using Clock = std::chrono::steady_clock;

constexpr double kDegPerRad = 180.0 / M_PI;

// The parts of the Wallpaper Engine SceneScript API that live on the JavaScript side.
// Native hooks: __mural_get(i, prop), __mural_set(i, prop, ...), __mural_find(name),
// __mural_count(), __mural_log(text).
constexpr const char* kPrelude = R"JS(
'use strict';
function __num(v, d) { return typeof v === 'number' && isFinite(v) ? v : d; }
class Vec2 {
  constructor(x, y) {
    if (typeof x === 'string') { const p = x.trim().split(/\s+/).map(Number); x = p[0]; y = p[1]; }
    else if (x && typeof x === 'object') { y = x.y; x = x.x; }
    this.x = __num(x, 0); this.y = y === undefined ? this.x : __num(y, 0);
  }
  copy() { return new Vec2(this.x, this.y); }
  add(o) { return typeof o === 'number' ? new Vec2(this.x + o, this.y + o) : new Vec2(this.x + o.x, this.y + o.y); }
  subtract(o) { return typeof o === 'number' ? new Vec2(this.x - o, this.y - o) : new Vec2(this.x - o.x, this.y - o.y); }
  multiply(o) { return typeof o === 'number' ? new Vec2(this.x * o, this.y * o) : new Vec2(this.x * o.x, this.y * o.y); }
  divide(o) { return typeof o === 'number' ? new Vec2(this.x / o, this.y / o) : new Vec2(this.x / o.x, this.y / o.y); }
  dot(o) { return this.x * o.x + this.y * o.y; }
  length() { return Math.hypot(this.x, this.y); }
  lengthSqr() { return this.x * this.x + this.y * this.y; }
  normalize() { const l = this.length() || 1; return new Vec2(this.x / l, this.y / l); }
  mix(o, t) { return new Vec2(this.x + (o.x - this.x) * t, this.y + (o.y - this.y) * t); }
  reflect(n) { const d = 2 * this.dot(n); return new Vec2(this.x - d * n.x, this.y - d * n.y); }
  perpendicular() { return new Vec2(-this.y, this.x); }
  equals(o) { return !!o && this.x === o.x && this.y === o.y; }
  toString() { return this.x + ' ' + this.y; }
}
class Vec3 {
  constructor(x, y, z) {
    if (typeof x === 'string') { const p = x.trim().split(/\s+/).map(Number); x = p[0]; y = p[1]; z = p[2]; }
    else if (x && typeof x === 'object') { z = x.z === undefined ? 0 : x.z; y = x.y; x = x.x; }
    this.x = __num(x, 0);
    if (y === undefined && z === undefined) { this.y = this.x; this.z = this.x; }
    else { this.y = __num(y, 0); this.z = __num(z, 0); }
  }
  copy() { return new Vec3(this.x, this.y, this.z); }
  add(o) { return typeof o === 'number' ? new Vec3(this.x + o, this.y + o, this.z + o) : new Vec3(this.x + o.x, this.y + o.y, this.z + (o.z || 0)); }
  subtract(o) { return typeof o === 'number' ? new Vec3(this.x - o, this.y - o, this.z - o) : new Vec3(this.x - o.x, this.y - o.y, this.z - (o.z || 0)); }
  multiply(o) { return typeof o === 'number' ? new Vec3(this.x * o, this.y * o, this.z * o) : new Vec3(this.x * o.x, this.y * o.y, this.z * (o.z === undefined ? 1 : o.z)); }
  divide(o) { return typeof o === 'number' ? new Vec3(this.x / o, this.y / o, this.z / o) : new Vec3(this.x / o.x, this.y / o.y, this.z / (o.z === undefined ? 1 : o.z)); }
  dot(o) { return this.x * o.x + this.y * o.y + this.z * (o.z || 0); }
  cross(o) { return new Vec3(this.y * o.z - this.z * o.y, this.z * o.x - this.x * o.z, this.x * o.y - this.y * o.x); }
  length() { return Math.hypot(this.x, this.y, this.z); }
  lengthSqr() { return this.x * this.x + this.y * this.y + this.z * this.z; }
  normalize() { const l = this.length() || 1; return new Vec3(this.x / l, this.y / l, this.z / l); }
  mix(o, t) { return new Vec3(this.x + (o.x - this.x) * t, this.y + (o.y - this.y) * t, this.z + (o.z - this.z) * t); }
  reflect(n) { const d = 2 * this.dot(n); return new Vec3(this.x - d * n.x, this.y - d * n.y, this.z - d * n.z); }
  equals(o) { return !!o && this.x === o.x && this.y === o.y && this.z === o.z; }
  toString() { return this.x + ' ' + this.y + ' ' + this.z; }
}
class Vec4 {
  constructor(x, y, z, w) {
    if (typeof x === 'string') { const p = x.trim().split(/\s+/).map(Number); x = p[0]; y = p[1]; z = p[2]; w = p[3]; }
    else if (x && typeof x === 'object') { w = x.w === undefined ? 0 : x.w; z = x.z === undefined ? 0 : x.z; y = x.y; x = x.x; }
    this.x = __num(x, 0);
    if (y === undefined) { this.y = this.z = this.w = this.x; }
    else { this.y = __num(y, 0); this.z = __num(z, 0); this.w = __num(w, 0); }
  }
  copy() { return new Vec4(this.x, this.y, this.z, this.w); }
  add(o) { return typeof o === 'number' ? new Vec4(this.x + o, this.y + o, this.z + o, this.w + o) : new Vec4(this.x + o.x, this.y + o.y, this.z + o.z, this.w + o.w); }
  subtract(o) { return typeof o === 'number' ? new Vec4(this.x - o, this.y - o, this.z - o, this.w - o) : new Vec4(this.x - o.x, this.y - o.y, this.z - o.z, this.w - o.w); }
  multiply(o) { return typeof o === 'number' ? new Vec4(this.x * o, this.y * o, this.z * o, this.w * o) : new Vec4(this.x * o.x, this.y * o.y, this.z * o.z, this.w * o.w); }
  divide(o) { return typeof o === 'number' ? new Vec4(this.x / o, this.y / o, this.z / o, this.w / o) : new Vec4(this.x / o.x, this.y / o.y, this.z / o.z, this.w / o.w); }
  dot(o) { return this.x * o.x + this.y * o.y + this.z * o.z + this.w * o.w; }
  length() { return Math.hypot(this.x, this.y, this.z, this.w); }
  normalize() { const l = this.length() || 1; return this.divide(l); }
  toString() { return this.x + ' ' + this.y + ' ' + this.z + ' ' + this.w; }
}
class Mat4 {
  constructor() { this.m = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]; }
  translation(v) { if (v === undefined) return new Vec3(this.m[12], this.m[13], this.m[14]); this.m[12] = v.x; this.m[13] = v.y; this.m[14] = v.z; return this; }
}
globalThis.Vec2 = Vec2; globalThis.Vec3 = Vec3; globalThis.Vec4 = Vec4; globalThis.Mat4 = Mat4;

// Mural: property timelines ({"animation": {"c0": [keys], "options": {...}}, "value": ...}).
// Keys have bezier handles; options: fps, length (frames), mode loop/mirror/single, name,
// startpaused; a timeline with options.parent follows the frame of its owner's timeline on that
// property.
const __timelines = [];
const __anim_fired = [];
globalThis.__mural_anim_take = function () {
  if (!__anim_fired.length) return '';
  const r = JSON.stringify(__anim_fired); __anim_fired.length = 0; return r;
};
function __curve(keys) {
  return (keys || []).filter((k) => k && typeof k.frame === 'number' && typeof k.value === 'number')
    .map((k) => ({ f: k.frame, v: k.value, bx: k.back ? k.back.x : -1, by: k.back ? k.back.y : 0, fx: k.front ? k.front.x : 1, fy: k.front ? k.front.y : 0 }))
    .sort((a, b) => a.f - b.f);
}
function __evalCurve(c, f) {
  if (!c.length) return 0;
  if (f <= c[0].f) return c[0].v;
  const last = c[c.length - 1];
  if (f >= last.f) return last.v;
  let i = 1; while (i < c.length && c[i].f < f) i++;
  const a = c[i - 1], b = c[i], seg = b.f - a.f;
  if (seg <= 0) return b.v;
  const x1 = a.f + Math.min(Math.max(a.fx, 0), 1) * seg, x2 = b.f + Math.min(Math.max(b.bx, -1), 0) * seg;
  const y1 = a.v + a.fy, y2 = b.v + b.by;
  const bez = (p0, p1, p2, p3, t) => { const u = 1 - t; return u * u * u * p0 + 3 * u * u * t * p1 + 3 * u * t * t * p2 + t * t * t * p3; };
  let lo = 0, hi = 1, t = 0.5;
  for (let k = 0; k < 24; k++) { t = (lo + hi) / 2; if (bez(a.f, x1, x2, b.f, t) < f) lo = t; else hi = t; }
  return bez(a.v, y1, y2, b.v, t);
}
class Timeline {
  constructor(json, owner, key) {
    const o = json.options || {};
    this.owner = owner; this.key = key;
    this.name = o.name || '';
    this.fps = o.fps > 0 ? o.fps : 30;
    this.length = o.length > 0 ? o.length : 1;
    this.mode = o.mode || 'loop';
    this.parentKey = o.parent && o.parent.key ? o.parent.key : '';
    this.playing = !o.startpaused;
    this.frame = 0; this.dir = 1; this.rate = 1;
    this.curves = [];
    for (let c = 0; json['c' + c]; c++) this.curves.push(__curve(json['c' + c]));
    this.frameCount = this.length; this.duration = this.length / this.fps;
    this.events = Array.isArray(o.events) ? o.events.filter((e) => e && typeof e.frame === 'number') : [];
  }
  fire(from, to) {
    for (const e of this.events)
      if (e.frame > from && e.frame <= to) __anim_fired.push({ owner: this.owner, name: e.name || '', frame: e.frame });
  }
  step(dt) {
    if (this.parentKey) {
      const p = __timelines.find((t) => t.owner === this.owner && t.key === this.parentKey && !t.parentKey);
      if (p) { this.frame = p.frame; return; }
    }
    if (!this.playing) return;
    const before = this.frame;
    this.frame += dt * this.fps * this.rate * this.dir;
    if (this.dir > 0 && this.events.length) {
      if (this.frame >= this.length && this.mode === 'loop') { this.fire(before, this.length); this.fire(-1, this.frame - this.length); }
      else this.fire(before, this.frame);
    }
    if (this.mode === 'single') {
      if (this.frame >= this.length) { this.frame = this.length; this.playing = false; }
    } else if (this.mode === 'mirror') {
      if (this.frame >= this.length) { this.frame = 2 * this.length - this.frame; this.dir = -1; }
      if (this.frame <= 0) { this.frame = -this.frame; this.dir = 1; }
    } else if (this.frame >= this.length) {
      this.frame %= this.length;
    }
  }
  value() { return this.curves.map((c) => __evalCurve(c, this.frame)); }
  play() { if (this.mode === 'single' && this.frame >= this.length) this.frame = 0; this.playing = true; }
  pause() { this.playing = false; }
  stop() { this.playing = false; this.frame = 0; this.dir = 1; }
  isPlaying() { return this.playing; }
  setFrame(f) { this.frame = Math.min(Math.max(Number(f) || 0, 0), this.length); }
  getFrame() { return this.frame; }
}
globalThis.__mural_anim_add = function (text, owner, key) {
  try { __timelines.push(new Timeline(JSON.parse(text), owner, key)); return __timelines.length - 1; }
  catch (e) { __mural_log('timeline: ' + e); return -1; }
};
globalThis.__mural_anim_value = function (i) { const t = __timelines[i]; return t ? t.value() : null; };
function __mural_anim_find(owner, name) {
  return __timelines.find((t) => t.owner === owner && (name === undefined || t.name === name)) || null;
}
// thisObject of a script on something that isn't a layer (a light's colour, a model's
// animation layer, the scene's ambient colour)
globalThis.__mural_owner = function (owner) {
  const m = /^A(\d+)_(\d+)$/.exec(owner);
  if (m) return new AnimationLayer(Number(m[1]), Number(m[2]));
  const l = /^L(\d+)$/.exec(owner);
  if (l) return __layer(Number(l[1]));
  return { getAnimation(n) { return __mural_anim_find(owner, n) || __stubAnimation; } };
};
const __stubAnimation = {
  play() {}, pause() {}, stop() {}, isPlaying() { return false; }, setFrame() {}, getFrame() { return 0; },
  frameCount: 1, duration: 0, rate: 1, name: '',
};
class Layer {
  constructor(i) { this.__i = i; }
  get name() { return this.__alias !== undefined ? this.__alias : __mural_get(this.__i, 7); }
  set name(v) { this.__alias = String(v); __layer_names[this.__alias] = this.__i; }
  get id() { return __mural_get(this.__i, 8); }
  get origin() { const a = __mural_get(this.__i, 0); return new Vec3(a[0], a[1], a[2]); }
  set origin(v) { if (v) __mural_set(this.__i, 0, v.x, v.y, v.z === undefined ? 0 : v.z); }
  get scale() { const a = __mural_get(this.__i, 1); return new Vec3(a[0], a[1], a[2]); }
  set scale(v) { if (v === undefined || v === null) return; if (typeof v === 'number') v = new Vec3(v); __mural_set(this.__i, 1, v.x, v.y, v.z === undefined ? 1 : v.z); }
  get angles() { const a = __mural_get(this.__i, 2); return new Vec3(a[0], a[1], a[2]); }
  set angles(v) { if (v) __mural_set(this.__i, 2, v.x, v.y, v.z === undefined ? 0 : v.z); }
  get visible() { return __mural_get(this.__i, 3); }
  set visible(v) { __mural_set(this.__i, 3, v ? 1 : 0); }
  get alpha() { return __mural_get(this.__i, 4); }
  set alpha(v) { __mural_set(this.__i, 4, Number(v)); }
  get color() { const a = __mural_get(this.__i, 5); return new Vec3(a[0], a[1], a[2]); }
  set color(v) { if (v) __mural_set(this.__i, 5, v.x, v.y, v.z); }
  get text() { return __mural_get(this.__i, 6); }
  set text(v) { __mural_set(this.__i, 6, String(v)); }
  get font() { return this.__font || null; }
  set font(v) {
    this.__font = v;
    // the text is rebuilt with it (on load; a later change restarts the scene)
    __mural_font(this.__i, v && typeof v === 'object' && v.path !== undefined ? String(v.path) : String(v || ''));
  }
  get pointsize() { return __mural_get(this.__i, 9); }
  set pointsize(v) { __mural_set(this.__i, 9, Number(v)); }
  get parallaxDepth() { return new Vec2(0, 0); }
  set parallaxDepth(v) {}
  getAnimation(n) { return __mural_anim_find('L' + this.__i, n) || __stubAnimation; }
  getTextureAnimation() { return __stubAnimation; }
  getParent() { return null; }
  getChildren() { return []; }
  getEffect() { return null; }
  getEffectCount() { return 0; }
  getAnimationLayerCount() { return __mural_al_count(this.__i); }
  getAnimationLayer(n) {
    const i = __mural_al_find(this.__i, typeof n === 'number' ? n : String(n), typeof n === 'number');
    return i < 0 ? null : new AnimationLayer(this.__i, i);
  }
  isDestroyed() { return false; }
}
// Mural: a model's animation layer (thisLayer.getAnimationLayer(name or index))
class AnimationLayer {
  constructor(l, i) { this.__l = l; this.__a = i; }
  __op(op, v) { return __mural_al(this.__l, this.__a, op, v === undefined ? 0 : Number(v)); }
  get name() { return __mural_al_name(this.__l, this.__a); }
  get frameCount() { return this.__op(12); }
  get fps() { return this.__op(13); }
  get duration() { const f = this.__op(13); return f > 0 ? this.__op(12) / f : 0; }
  get rate() { return this.__op(2); }
  set rate(v) { this.__op(3, v); }
  get blend() { return this.__op(4); }
  set blend(v) { this.__op(5, v); }
  get visible() { return this.__op(6) !== 0; }
  set visible(v) { this.__op(7, v ? 1 : 0); }
  getFrame() { return this.__op(0); }
  setFrame(f) { this.__op(1, f); }
  play() { this.__op(8); }
  pause() { this.__op(9); }
  stop() { this.__op(10); }
  isPlaying() { return this.__op(11) !== 0; }
  getAnimation(n) { return __mural_anim_find('A' + this.__l + '_' + this.__a, n) || __stubAnimation; }
}
// Mural: layers a script creates (thisScene.createLayer). They hold their properties for the
// scripts that read them back (helper layers carrying state); they aren't drawn.
const __virtual = [];
const __v3 = (v, d) => v === undefined || v === null ? d : (typeof v === 'number' ? new Vec3(v, v, v) : new Vec3(v.x, v.y, v.z === undefined ? d.z : v.z));
class VirtualLayer extends Layer {
  constructor(name) {
    super(-1);
    this.__s = { name: name || '', origin: new Vec3(0, 0, 0), scale: new Vec3(1, 1, 1), angles: new Vec3(0, 0, 0),
                 visible: true, alpha: 1, color: new Vec3(1, 1, 1), text: '', pointsize: 0, destroyed: false };
  }
  get name() { return this.__s.name; }
  set name(v) { this.__s.name = String(v); }
  get id() { return -1; }
  get origin() { return __v3(this.__s.origin, this.__s.origin); }
  set origin(v) { this.__s.origin = __v3(v, this.__s.origin); }
  get scale() { return __v3(this.__s.scale, this.__s.scale); }
  set scale(v) { this.__s.scale = __v3(v, this.__s.scale); }
  get angles() { return __v3(this.__s.angles, this.__s.angles); }
  set angles(v) { this.__s.angles = __v3(v, this.__s.angles); }
  get visible() { return this.__s.visible; }
  set visible(v) { this.__s.visible = !!v; }
  get alpha() { return this.__s.alpha; }
  set alpha(v) { this.__s.alpha = Number(v); }
  get color() { return __v3(this.__s.color, this.__s.color); }
  set color(v) { this.__s.color = __v3(v, this.__s.color); }
  get text() { return this.__s.text; }
  set text(v) { this.__s.text = String(v); }
  get pointsize() { return this.__s.pointsize; }
  set pointsize(v) { this.__s.pointsize = Number(v); }
  isDestroyed() { return this.__s.destroyed; }
}
const __layers = [];
const __layer_names = {}; // Mural: names scripts give layers (created ones especially)
function __layer(i) {
  if (typeof i !== 'number' || i < 0 || i >= __mural_count()) return null;
  return __layers[i] || (__layers[i] = new Layer(i));
}
globalThis.__mural_cam = [0, 0, 1, 0, 0, 0, 0, 1, 0];
globalThis.__mural_cam_set = null;
globalThis.__mural_cam_take = function () {
  const t = globalThis.__mural_cam_set;
  globalThis.__mural_cam_set = null;
  if (!t) return null;
  const v = (o, d) => o && typeof o.x === 'number' ? [o.x, o.y, o.z] : d;
  const c = globalThis.__mural_cam;
  return [].concat(v(t.eye, c.slice(0, 3)), v(t.center, c.slice(3, 6)), v(t.up, c.slice(6, 9)));
};
globalThis.thisScene = {
  getLayer(n) {
    if (typeof n === 'number') return n >= 100000 ? (__virtual[n - 100000] || null) : __layer(n);
    const named = __layer_names[String(n)];
    if (named !== undefined) return __layer(named);
    return __layer(__mural_find(String(n))) || __virtual.find(l => l && l.name === String(n)) || null;
  },
  getLayerByID(id) { return __layer(__mural_find_id(Number(id))); },
  getLayerCount() { return __mural_count(); },
  getLayerIndex(l) {
    if (typeof l === 'string') {
      if (__layer_names[l] !== undefined) return __layer_names[l];
      const i = __mural_find(l); if (i >= 0) return i; l = this.getLayer(l);
    }
    if (l instanceof VirtualLayer) { const i = __virtual.indexOf(l); return i < 0 ? -1 : 100000 + i; }
    return l && typeof l.__i === 'number' ? l.__i : -1;
  },
  enumerateLayers() { const a = []; for (let i = 0; i < __mural_count(); i++) a.push(__layer(i)); for (const v of __virtual) if (v) a.push(v); return a; },
  sortLayer() {},
  createLayer(cfg) {
    const path = typeof cfg === 'string' ? cfg : (cfg && typeof cfg === 'object' && typeof cfg.image === 'string' ? cfg.image : '');
    const pool = path && globalThis.__mural_pools ? globalThis.__mural_pools[path] : null;
    if (pool && pool.length) {
      const l = __layer(pool.pop());
      l.__pool = path;
      l.visible = true;
      if (cfg && typeof cfg === 'object')
        for (const k of ['origin', 'scale', 'angles', 'visible', 'alpha', 'color']) if (cfg[k] !== undefined) l[k] = cfg[k];
      return l;
    }
    const l = new VirtualLayer(cfg && typeof cfg === 'object' && cfg.name ? String(cfg.name) : '');
    if (cfg && typeof cfg === 'object') {
      for (const k of ['origin', 'scale', 'angles', 'visible', 'alpha', 'color', 'text']) if (cfg[k] !== undefined) l[k] = cfg[k];
    }
    __virtual.push(l);
    return l;
  },
  destroyLayer(l) {
    if (l && l.__pool && globalThis.__mural_pools) {
      l.visible = false;
      const p = globalThis.__mural_pools[l.__pool];
      if (p && p.indexOf(l.__i) < 0) p.push(l.__i);
      l.__pool = undefined;
      return true;
    }
    const i = __virtual.indexOf(l); if (i >= 0) { l.__s.destroyed = true; __virtual[i] = null; } },
  getInitialLayerConfig(l) { return l ? { origin: l.origin, scale: l.scale, angles: l.angles, visible: l.visible, alpha: l.alpha } : null; },
  getCameraTransforms() {
    const c = globalThis.__mural_cam;
    return { eye: new Vec3(c[0], c[1], c[2]), center: new Vec3(c[3], c[4], c[5]), up: new Vec3(c[6], c[7], c[8]) };
  },
  setCameraTransforms(t) { if (t && typeof t === 'object') globalThis.__mural_cam_set = t; },
  clearColor: new Vec3(0, 0, 0), bloom: false, bloomStrength: 0, bloomThreshold: 0,
};
globalThis.engine = {
  frametime: 1 / 60, runtime: 0, timeOfDay: 0,
  screenResolution: new Vec2(1920, 1080), canvasSize: new Vec2(1920, 1080),
  userProperties: {},
  isDesktopDevice() { return true; }, isMobileDevice() { return false; }, isTabletDevice() { return false; },
  isWallpaper() { return true; }, isScreensaver() { return false; }, isRunningInEditor() { return false; },
  isPortrait() { return this.screenResolution.y > this.screenResolution.x; },
  isLandscape() { return this.screenResolution.y <= this.screenResolution.x; },
  openUserShortcut() {}, setTimeout(f, ms) { return setTimeout(f, ms); }, setInterval(f, ms) { return setInterval(f, ms); },
  AUDIO_RESOLUTION_16: 16, AUDIO_RESOLUTION_32: 32, AUDIO_RESOLUTION_64: 64,
  registerAudioBuffers(n) {
    n = n === 32 || n === 64 ? n : 16;
    const b = { left: new Float32Array(n), right: new Float32Array(n), average: new Float32Array(n), resolution: n };
    __audioBuffers.push(b);
    globalThis.__mural_wants_audio = true;
    return b;
  },
  registerAsset(path) { return { path: String(path) }; },
};
const __audioBuffers = [];
globalThis.__mural_audio = function (a) {
  // a = [l16(16), r16(16), l32(32), r32(32), l64(64), r64(64)]
  for (const b of __audioBuffers) {
    const off = b.resolution === 16 ? 0 : b.resolution === 32 ? 32 : 96;
    for (let i = 0; i < b.resolution; i++) {
      const l = a[off + i], r = a[off + b.resolution + i];
      b.left[i] = l; b.right[i] = r; b.average[i] = (l + r) * 0.5;
    }
  }
};
globalThis.MediaPlaybackEvent = { PLAYBACK_STOPPED: 0, PLAYBACK_PLAYING: 1, PLAYBACK_PAUSED: 2 };
globalThis.MediaPropertiesEvent = {}; globalThis.MediaThumbnailEvent = {};
globalThis.MediaStatusEvent = {}; globalThis.MediaTimelineEvent = {};
globalThis.CursorEvent = {};
globalThis.input = {
  cursorWorldPosition: new Vec3(0, 0, 0), cursorScreenPosition: new Vec2(0, 0),
  cursorLeftDown: false, cursorRightDown: false,
};
globalThis.shared = {};
const __storage = new Map();
globalThis.localStorage = {
  get(k) { return __storage.get(k); }, set(k, v) { __storage.set(k, v); },
  delete(k) { __storage.delete(k); }, clear() { __storage.clear(); },
  getItem(k) { return __storage.has(k) ? __storage.get(k) : null; }, setItem(k, v) { __storage.set(k, v); },
  removeItem(k) { __storage.delete(k); },
};
globalThis.console = {
  log(...a) { __mural_log(a.map(String).join(' ')); }, info(...a) { __mural_log(a.map(String).join(' ')); },
  warn(...a) { __mural_log(a.map(String).join(' ')); }, error(...a) { __mural_log(a.map(String).join(' ')); },
};
let __timerId = 1; const __timers = new Map();
globalThis.setTimeout = function (f, ms) { const id = __timerId++; __timers.set(id, { f, at: engine.runtime + (ms || 0) / 1000, every: 0 }); return id; };
globalThis.setInterval = function (f, ms) { const id = __timerId++; const s = Math.max((ms || 0) / 1000, 0.001); __timers.set(id, { f, at: engine.runtime + s, every: s }); return id; };
globalThis.clearTimeout = globalThis.clearInterval = function (id) { __timers.delete(id); };
globalThis.__mural_tick = function () {
  for (const t of __timelines) if (!t.parentKey) t.step(engine.frametime);
  for (const t of __timelines) if (t.parentKey) t.step(engine.frametime);
  for (const [id, t] of [...__timers]) {
    if (engine.runtime < t.at) continue;
    if (t.every > 0) t.at += t.every; else __timers.delete(id);
    try { t.f(); } catch (e) { __mural_log('timer: ' + e); }
  }
};
function __convertLike(base, v) {
  if (base instanceof Vec3 && typeof v === 'string') return new Vec3(v);
  if (base instanceof Vec2 && typeof v === 'string') return new Vec2(v);
  if (typeof base === 'number' && typeof v === 'string' && v.trim() !== '' && !isNaN(Number(v))) return Number(v);
  return v;
}
globalThis.createScriptProperties = function () {
  const values = {};
  const add = (o) => { if (o && o.name !== undefined) values[o.name] = o.value; return b; };
  const b = {
    addCheckbox: add, addSlider: add, addTextInput: add, addText: add, addFile: add, addDirectory: add,
    addColor(o) { if (o && o.name !== undefined) values[o.name] = typeof o.value === 'string' ? new Vec3(o.value) : o.value; return b; },
    addCombo(o) {
      if (o && o.name !== undefined)
        values[o.name] = o.value !== undefined ? o.value : (o.options && o.options[0] ? o.options[0].value : undefined);
      return b;
    },
    finish() {
      const over = globalThis.__mural_props || {};
      for (const k in over) values[k] = k in values ? __convertLike(values[k], over[k]) : over[k];
      return values;
    },
  };
  return b;
};
globalThis.__layer = __layer;
globalThis.__mural_event = function (o) {
  if (o && o.worldPosition) o.worldPosition = new Vec3(o.worldPosition.x, o.worldPosition.y, o.worldPosition.z || 0);
  if (o && o.screenPosition) o.screenPosition = new Vec2(o.screenPosition.x, o.screenPosition.y);
  if (o && typeof o === 'object')
    for (const k of ['primaryColor', 'secondaryColor', 'tertiaryColor', 'textColor', 'highContrastColor'])
      if (typeof o[k] === 'string') o[k] = new Vec3(o[k]);
  return o;
};
globalThis.__vec = function (n, x, y, z, w) { return n === 2 ? new Vec2(x, y) : n === 4 ? new Vec4(x, y, z, w) : new Vec3(x, y, z); };
)JS";

// Modules Wallpaper Engine provides to scripts (import * as WEMath from 'WEMath')
constexpr const char* kWEMath = R"JS(
export const PI = Math.PI;
export const deg2rad = Math.PI / 180;
export const rad2deg = 180 / Math.PI;
export function mix(a, b, t) { return typeof a === 'number' ? a + (b - a) * t : a.mix(b, t); }
export function smoothStep(e0, e1, x) { const t = Math.min(Math.max((x - e0) / (e1 - e0), 0), 1); return t * t * (3 - 2 * t); }
export function clamp(x, a, b) { return Math.min(Math.max(x, a), b); }
export function fract(x) { return x - Math.floor(x); }
export function step(e, x) { return x < e ? 0 : 1; }
)JS";
constexpr const char* kWEVector = R"JS(
export function angleVector2(deg) { const r = deg * Math.PI / 180; return new Vec2(Math.cos(r), Math.sin(r)); }
export function vectorAngle2(v) { return Math.atan2(v.y, v.x) * 180 / Math.PI; }
)JS";
constexpr const char* kWEColor = R"JS(
export function rgb2hsv(c) {
  const r = c.x, g = c.y, b = c.z, max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min;
  let h = 0;
  if (d > 0) { if (max === r) h = ((g - b) / d) % 6; else if (max === g) h = (b - r) / d + 2; else h = (r - g) / d + 4; h /= 6; if (h < 0) h += 1; }
  return new Vec3(h, max === 0 ? 0 : d / max, max);
}
export function hsv2rgb(c) {
  const h = c.x * 6, s = c.y, v = c.z, i = Math.floor(h) % 6, f = h - Math.floor(h);
  const p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
  return [new Vec3(v, t, p), new Vec3(q, v, p), new Vec3(p, v, t), new Vec3(p, q, v), new Vec3(t, p, v), new Vec3(v, p, q)][(i + 6) % 6];
}
export function normalizeColor(c) { return new Vec3(c.x / 255, c.y / 255, c.z / 255); }
export function expandColor(c) { return new Vec3(c.x * 255, c.y * 255, c.z * 255); }
)JS";

struct Value {
    enum class Kind
    {
        None,
        Num,
        Bool,
        Str,
        Vec
    };
    Kind                  kind { Kind::None };
    std::array<double, 4> v { 0, 0, 0, 0 };
    int                   dims { 0 };
    bool                  b { false };
    std::string           s;
};

std::vector<double> ParseFloats(const std::string& text) {
    std::vector<double> out;
    std::istringstream  in(text);
    double              d;
    while (in >> d) out.push_back(d);
    return out;
}

// Latest media player state, shared by the process (one scene per mural-scene process)
std::mutex  g_media_mutex;
std::string g_media_json;
uint64_t    g_media_version { 0 };
std::mutex                                 g_click_mutex;
std::vector<std::pair<float, float>>       g_clicks;

} // namespace

namespace
{
std::atomic<bool> g_mouse_enabled { false };
}
void WPSceneScriptHost::SetMouseEnabled(bool v) { g_mouse_enabled = v; }
bool WPSceneScriptHost::MouseEnabled() { return g_mouse_enabled; }

void WPSceneScriptHost::QueueClick(float x, float y) {
    if (! g_mouse_enabled) return;
    std::lock_guard<std::mutex> lk(g_click_mutex);
    if (g_clicks.size() < 16) g_clicks.emplace_back(x, y);
}

void WPSceneScriptHost::SetMedia(const std::string& json) {
    std::lock_guard<std::mutex> lk(g_media_mutex);
    if (json == g_media_json) return;
    g_media_json = json;
    g_media_version++;
}

struct WPSceneScriptHost::Impl {
    std::unordered_map<i32, AnimLayerApi> anim_layers;
    std::map<std::string, std::vector<i32>> pools;
    std::map<i32, std::string>              fonts; // layer.font set by scripts
    struct Layer {
        LayerInit            init;
        std::array<float, 3> origin, scale, angles; // angles in degrees, as scripts see them
        bool                 visible { true };
        float                alpha { 1 };
        std::array<float, 3> color;
        std::string          text;
        Eigen::Vector3f      offset { 0, 0, 0 }; // node translate minus origin (alignment)
        bool                 dirty_transform { false };
        bool                 hovered { false };
        bool                 dirty_alpha { false };
    };
    struct Script {
        bool           uniform { false };
        i32            layer { -1 };
        LayerProp      prop { LayerProp::Origin };
        SceneNode*     node { nullptr };
        std::string    uniform_name;
        std::string    source;
        nlohmann::json props; // resolved scriptproperties overrides
        Value          current;
        JSValue        update { JS_UNDEFINED }, init { JS_UNDEFINED }, apply { JS_UNDEFINED };
        JSValue        ns { JS_UNDEFINED }; // module namespace, for event handlers
        bool           broken { false };
        int            errors { 0 };
        std::string    label;
        // Mural: a property that isn't a layer's (light colour, animation-layer blend...)
        std::function<void(const Value&)> sink;
        std::string                       owner; // timelines' owner ("L<layer>" or "C<n>")
        std::string                       key;   // the property's name
        nlohmann::json                    anim;  // its timeline, if any
        int                               anim_index { -1 };
        bool                              anim_relative { false };
        bool                              anim_degrees { false }; // timeline in radians, value in degrees
        Value                             base;
    };

    JSRuntime*                           rt { nullptr };
    JSContext*                           ctx { nullptr };
    std::vector<Layer>                   layers;
    std::unordered_map<std::string, i32> by_name;
    std::unordered_map<i32, i32>         by_id;
    std::vector<Script>                  scripts;
    nlohmann::json                       user_props = nlohmann::json::object();
    std::unordered_map<SceneNode*, UniformList> uniforms;
    std::unordered_map<SceneNode*, UniformList> alpha_uniforms; // merged into uniforms each frame
    Clock::time_point                    deadline {};
    bool                                 started { false };
    uint64_t                             media_seen { 0 };
    nlohmann::json                       media_last = nlohmann::json::object();
    bool                                 failed { false };
    int                                  logs { 0 };

    ~Impl() {
        if (ctx) {
            for (auto& s : scripts) {
                JS_FreeValue(ctx, s.update);
                JS_FreeValue(ctx, s.init);
                JS_FreeValue(ctx, s.apply);
                JS_FreeValue(ctx, s.ns);
            }
            JS_FreeContext(ctx);
        }
        if (rt) JS_FreeRuntime(rt);
    }

    std::string TakeException() {
        JSValue     e = JS_GetException(ctx);
        std::string out;
        if (const char* s = JS_ToCString(ctx, e)) {
            out = s;
            JS_FreeCString(ctx, s);
        }
        if (JS_IsObject(e)) {
            JSValue st = JS_GetPropertyStr(ctx, e, "stack");
            if (const char* s = JS_IsString(st) ? JS_ToCString(ctx, st) : nullptr) {
                out += "\n";
                out += s;
                JS_FreeCString(ctx, s);
            }
            JS_FreeValue(ctx, st);
        }
        JS_FreeValue(ctx, e);
        return out;
    }

    void Arm(int ms) { deadline = Clock::now() + std::chrono::milliseconds(ms); }

    JSValue ToJS(const Value& v) {
        switch (v.kind) {
        case Value::Kind::Num: return JS_NewFloat64(ctx, v.v[0]);
        case Value::Kind::Bool: return JS_NewBool(ctx, v.b);
        case Value::Kind::Str: return JS_NewStringLen(ctx, v.s.data(), v.s.size());
        case Value::Kind::Vec: {
            JSValue global = JS_GetGlobalObject(ctx);
            JSValue fn     = JS_GetPropertyStr(ctx, global, "__vec");
            JSValue args[5] = { JS_NewInt32(ctx, v.dims),
                                JS_NewFloat64(ctx, v.v[0]),
                                JS_NewFloat64(ctx, v.v[1]),
                                JS_NewFloat64(ctx, v.v[2]),
                                JS_NewFloat64(ctx, v.v[3]) };
            JSValue r       = JS_Call(ctx, fn, JS_UNDEFINED, 5, args);
            JS_FreeValue(ctx, fn);
            JS_FreeValue(ctx, global);
            return r;
        }
        default: return JS_UNDEFINED;
        }
    }

    // Reads a script result into `out`, keeping the target's kind where possible.
    bool FromJS(JSValueConst r, Value& out) {
        if (JS_IsUndefined(r) || JS_IsNull(r)) return false;
        if (JS_IsBool(r)) {
            const bool b = JS_ToBool(ctx, r);
            if (out.kind == Value::Kind::Num) out.v[0] = b ? 1 : 0;
            else {
                out.kind = Value::Kind::Bool;
                out.b    = b;
            }
            return true;
        }
        if (JS_IsNumber(r)) {
            double d = 0;
            JS_ToFloat64(ctx, &d, r);
            if (! std::isfinite(d)) return false;
            if (out.kind == Value::Kind::Bool) out.b = d != 0;
            else if (out.kind == Value::Kind::Vec) out.v.fill(d);
            else {
                out.kind = Value::Kind::Num;
                out.v[0] = d;
            }
            return true;
        }
        if (JS_IsString(r)) {
            const char* s = JS_ToCString(ctx, r);
            if (! s) return false;
            std::string str(s);
            JS_FreeCString(ctx, s);
            if (out.kind == Value::Kind::Vec || out.kind == Value::Kind::Num) {
                auto f = ParseFloats(str);
                for (usize i = 0; i < f.size() && i < 4; i++) out.v[i] = f[i];
            } else {
                out.kind = Value::Kind::Str;
                out.s    = std::move(str);
            }
            return true;
        }
        if (JS_IsObject(r)) {
            static const char* keys[4] = { "x", "y", "z", "w" };
            int                n       = 0;
            for (int i = 0; i < 4; i++) {
                JSValue c = JS_GetPropertyStr(ctx, r, keys[i]);
                double  d = 0;
                if (JS_IsNumber(c) && JS_ToFloat64(ctx, &d, c) == 0 && std::isfinite(d)) {
                    out.v[(usize)i] = d;
                    n               = i + 1;
                }
                JS_FreeValue(ctx, c);
            }
            if (n == 0) return false;
            if (out.kind == Value::Kind::Num) return true; // keeps x
            if (out.kind != Value::Kind::Vec) {
                out.kind = Value::Kind::Vec;
                out.dims = n;
            }
            return true;
        }
        return false;
    }

    // ---- native hooks
    static Impl* Self(JSContext* c) { return static_cast<Impl*>(JS_GetContextOpaque(c)); }

    static const AnimLayerApi* AlApi(JSContext* c, JSValueConst v) {
        int32_t l = -1;
        JS_ToInt32(c, &l, v);
        auto* self = Self(c);
        auto  it   = self->anim_layers.find(l);
        return it == self->anim_layers.end() ? nullptr : &it->second;
    }
    static JSValue NativeAl(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        if (argc < 4) return JS_NewFloat64(c, 0);
        const auto* api = AlApi(c, argv[0]);
        int32_t     idx = -1, op = 0;
        double      arg = 0;
        JS_ToInt32(c, &idx, argv[1]);
        JS_ToInt32(c, &op, argv[2]);
        JS_ToFloat64(c, &arg, argv[3]);
        if (! api || idx < 0 || idx >= (int32_t)api->names.size() || ! api->call)
            return JS_NewFloat64(c, 0);
        return JS_NewFloat64(c, api->call(idx, op, arg));
    }
    static JSValue NativeAlFind(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        if (argc < 3) return JS_NewInt32(c, -1);
        const auto* api = AlApi(c, argv[0]);
        if (! api) return JS_NewInt32(c, -1);
        if (JS_ToBool(c, argv[2])) {
            int32_t i = -1;
            JS_ToInt32(c, &i, argv[1]);
            return JS_NewInt32(c, i >= 0 && i < (int32_t)api->names.size() ? i : -1);
        }
        const char* s = JS_ToCString(c, argv[1]);
        if (! s) return JS_NewInt32(c, -1);
        int32_t found = -1;
        for (usize i = 0; i < api->names.size(); i++)
            if (api->names[i] == s) {
                found = (int32_t)i;
                break;
            }
        JS_FreeCString(c, s);
        return JS_NewInt32(c, found);
    }
    static JSValue NativeAlCount(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        const auto* api = argc > 0 ? AlApi(c, argv[0]) : nullptr;
        return JS_NewInt32(c, api ? (int32_t)api->names.size() : 0);
    }
    static JSValue NativeAlName(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        const auto* api = argc > 1 ? AlApi(c, argv[0]) : nullptr;
        int32_t     i   = -1;
        if (argc > 1) JS_ToInt32(c, &i, argv[1]);
        if (! api || i < 0 || i >= (int32_t)api->names.size()) return JS_NewString(c, "");
        return JS_NewString(c, api->names[(usize)i].c_str());
    }
    static JSValue NativeFont(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        if (argc < 2) return JS_UNDEFINED;
        int32_t i = -1;
        JS_ToInt32(c, &i, argv[0]);
        const char* s = JS_ToCString(c, argv[1]);
        if (s && i >= 0) Self(c)->fonts[i] = s;
        if (s) JS_FreeCString(c, s);
        return JS_UNDEFINED;
    }
    static JSValue NativeCount(JSContext* c, JSValueConst, int, JSValueConst*) {
        return JS_NewInt32(c, (int32_t)Self(c)->layers.size());
    }
    static JSValue NativeFind(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        if (argc < 1) return JS_NewInt32(c, -1);
        const char* s = JS_ToCString(c, argv[0]);
        if (! s) return JS_NewInt32(c, -1);
        auto* self = Self(c);
        auto  it   = self->by_name.find(s);
        JS_FreeCString(c, s);
        return JS_NewInt32(c, it == self->by_name.end() ? -1 : it->second);
    }
    static JSValue NativeFindId(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        int32_t id = 0;
        if (argc < 1 || JS_ToInt32(c, &id, argv[0])) return JS_NewInt32(c, -1);
        auto* self = Self(c);
        auto  it   = self->by_id.find(id);
        return JS_NewInt32(c, it == self->by_id.end() ? -1 : it->second);
    }
    static JSValue NativeLog(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        auto* self = Self(c);
        if (argc < 1 || self->logs > 200) return JS_UNDEFINED; // don't flood the log
        if (const char* s = JS_ToCString(c, argv[0])) {
            LOG_INFO("scene script: %s", s);
            JS_FreeCString(c, s);
            self->logs++;
        }
        return JS_UNDEFINED;
    }
    static JSValue Array3(JSContext* c, const std::array<float, 3>& a) {
        JSValue arr = JS_NewArray(c);
        for (uint32_t i = 0; i < 3; i++) JS_SetPropertyUint32(c, arr, i, JS_NewFloat64(c, a[i]));
        return arr;
    }
    static JSValue NativeGet(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        auto*   self = Self(c);
        int32_t i = -1, prop = 0;
        if (argc < 2 || JS_ToInt32(c, &i, argv[0]) || JS_ToInt32(c, &prop, argv[1]) || i < 0 ||
            i >= (int32_t)self->layers.size())
            return JS_UNDEFINED;
        auto& l = self->layers[(usize)i];
        switch (prop) {
        case 0: return Array3(c, l.origin);
        case 1: return Array3(c, l.scale);
        case 2: return Array3(c, l.angles);
        case 3: return JS_NewBool(c, l.visible);
        case 4: return JS_NewFloat64(c, l.alpha);
        case 5: return Array3(c, l.color);
        case 6: return JS_NewStringLen(c, l.text.data(), l.text.size());
        case 7: return JS_NewStringLen(c, l.init.name.data(), l.init.name.size());
        case 8: return JS_NewInt32(c, l.init.id);
        case 9: return JS_NewFloat64(c, l.init.pointsizeTarget ? *l.init.pointsizeTarget : 0.0);
        default: return JS_UNDEFINED;
        }
    }
    static JSValue NativeSet(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        auto*   self = Self(c);
        int32_t i = -1, prop = 0;
        if (argc < 3 || JS_ToInt32(c, &i, argv[0]) || JS_ToInt32(c, &prop, argv[1]) || i < 0 ||
            i >= (int32_t)self->layers.size())
            return JS_UNDEFINED;
        auto& l    = self->layers[(usize)i];
        auto  vec3 = [&](std::array<float, 3>& dst) {
            for (int k = 0; k < 3 && 2 + k < argc; k++) {
                double d = 0;
                if (JS_ToFloat64(c, &d, argv[2 + k]) == 0 && std::isfinite(d)) dst[(usize)k] = (float)d;
            }
        };
        switch (prop) {
        case 0:
            vec3(l.origin);
            l.dirty_transform = true;
            break;
        case 1:
            vec3(l.scale);
            l.dirty_transform = true;
            break;
        case 2:
            vec3(l.angles);
            l.dirty_transform = true;
            break;
        case 3: l.visible = JS_ToBool(c, argv[2]); break;
        case 4: {
            double d = 1;
            if (JS_ToFloat64(c, &d, argv[2]) == 0 && std::isfinite(d)) l.alpha = (float)d;
            l.dirty_alpha = true;
            break;
        }
        case 5:
            vec3(l.color);
            l.dirty_alpha = true;
            break;
        case 9: {
            double d = 0;
            if (l.init.pointsizeTarget && JS_ToFloat64(c, &d, argv[2]) == 0 && std::isfinite(d) && d > 0)
                *l.init.pointsizeTarget = (float)d;
            break;
        }
        case 6:
            if (const char* s = JS_ToCString(c, argv[2])) {
                l.text = s;
                JS_FreeCString(c, s);
                if (l.init.textTarget) *l.init.textTarget = l.text;
            }
            break;
        default: break;
        }
        return JS_UNDEFINED;
    }

    static int Interrupt(JSContext*, void* opaque) {
        return Clock::now() > static_cast<Impl*>(opaque)->deadline ? 1 : 0;
    }

    static JSModuleDef* LoadModule(JSContext* c, const char* name, void*) {
        const char* src = nullptr;
        if (std::strcmp(name, "WEMath") == 0) src = kWEMath;
        else if (std::strcmp(name, "WEVector") == 0) src = kWEVector;
        else if (std::strcmp(name, "WEColor") == 0) src = kWEColor;
        if (! src) {
            JS_ThrowReferenceError(c, "module '%s' is not available", name);
            return nullptr;
        }
        JSValue fn = JS_Eval(c, src, std::strlen(src), name,
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(fn)) return nullptr;
        auto* m = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(fn));
        JS_FreeValue(c, fn);
        return m;
    }

    void RunJobs() {
        JSContext* job_ctx = nullptr;
        for (int i = 0; i < 1000 && JS_ExecutePendingJob(rt, &job_ctx) > 0; i++) {
        }
    }

    bool Boot() {
        rt = JS_NewRuntime();
        if (! rt) return false;
        JS_SetMemoryLimit(rt, 64u * 1024u * 1024u);
        JS_SetMaxStackSize(rt, 0); // the render thread's stack differs from the loader's
        JS_SetInterruptHandler(rt, &Interrupt, this);
        JS_SetModuleLoaderFunc(rt, nullptr, &LoadModule, nullptr);
        ctx = JS_NewContext(rt);
        if (! ctx) return false;
        JS_SetContextOpaque(ctx, this);
        JSValue global = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, global, "__mural_get", JS_NewCFunction(ctx, &NativeGet, "__mural_get", 2));
        JS_SetPropertyStr(ctx, global, "__mural_set", JS_NewCFunction(ctx, &NativeSet, "__mural_set", 5));
        JS_SetPropertyStr(ctx, global, "__mural_find", JS_NewCFunction(ctx, &NativeFind, "__mural_find", 1));
        JS_SetPropertyStr(ctx, global, "__mural_find_id", JS_NewCFunction(ctx, &NativeFindId, "__mural_find_id", 1));
        JS_SetPropertyStr(ctx, global, "__mural_count", JS_NewCFunction(ctx, &NativeCount, "__mural_count", 0));
        JS_SetPropertyStr(ctx, global, "__mural_font", JS_NewCFunction(ctx, &NativeFont, "__mural_font", 2));
        JS_SetPropertyStr(ctx, global, "__mural_al", JS_NewCFunction(ctx, &NativeAl, "__mural_al", 4));
        JS_SetPropertyStr(ctx, global, "__mural_al_find", JS_NewCFunction(ctx, &NativeAlFind, "__mural_al_find", 3));
        JS_SetPropertyStr(ctx, global, "__mural_al_count", JS_NewCFunction(ctx, &NativeAlCount, "__mural_al_count", 1));
        JS_SetPropertyStr(ctx, global, "__mural_al_name", JS_NewCFunction(ctx, &NativeAlName, "__mural_al_name", 2));
        JS_SetPropertyStr(ctx, global, "__mural_log", JS_NewCFunction(ctx, &NativeLog, "__mural_log", 1));
        JS_FreeValue(ctx, global);
        Arm(2000);
        JSValue r = JS_Eval(ctx, kPrelude, std::strlen(kPrelude), "<mural-prelude>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) {
            LOG_ERROR("scene scripts: prelude failed: %s", TakeException().c_str());
            return false;
        }
        JS_FreeValue(ctx, r);
        return true;
    }

    void SetGlobalJson(const char* name, const nlohmann::json& value) {
        const std::string text   = value.dump();
        JSValue           v      = JS_ParseJSON(ctx, text.data(), text.size(), "<json>");
        JSValue           global = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, global, name, JS_IsException(v) ? JS_NewObject(ctx) : v);
        JS_FreeValue(ctx, global);
    }

    // user property values as scripts see them: colors as Vec3
    void SetUserPropsGlobal() {
        SetGlobalJson("__mural_user", user_props);
        const char* fix = R"JS((function () {
            const u = globalThis.__mural_user;
            for (const k in u) {
              const v = u[k];
              if (typeof v === 'string') { const p = v.trim().split(/\s+/); if ((p.length === 3 || p.length === 4) && p.every((x) => x !== '' && !isNaN(Number(x)))) u[k] = new Vec3(v); }
            }
            engine.userProperties = u;
        })())JS";
        JSValue r = JS_Eval(ctx, fix, std::strlen(fix), "<mural-user>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) TakeException();
        JS_FreeValue(ctx, r);
    }

    bool Compile(Script& s, usize index) {
        s.label = "script" + std::to_string(index) + "-" +
                  (s.layer >= 0 ? layers[(usize)s.layer].init.name : std::string("?")) + "-" +
                  (s.uniform ? s.uniform_name : std::to_string((int)s.prop)) + ".js";
        const std::string obj = s.sink ? "__mural_owner(\"" + s.owner + "\")" : std::string("thisLayer");
        const std::string src = "const thisLayer = __layer(" + std::to_string(s.layer) +
                                "); const thisObject = " + obj + ";\n" + s.source;
        Arm(1000);
        JSValue fn = JS_Eval(ctx, src.data(), src.size(), s.label.c_str(),
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(fn)) {
            LOG_ERROR("scene script %s: %s", s.label.c_str(), TakeException().c_str());
            return false;
        }
        auto* mod = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(fn));
        SetGlobalJson("__mural_props", s.props.is_object() ? s.props : nlohmann::json::object());
        JSValue r = JS_EvalFunction(ctx, fn);
        if (JS_IsException(r)) {
            LOG_ERROR("scene script %s: %s", s.label.c_str(), TakeException().c_str());
            return false;
        }
        RunJobs();
        if (JS_PromiseState(ctx, r) == JS_PROMISE_REJECTED) {
            JSValue     why = JS_PromiseResult(ctx, r);
            const char* str = JS_ToCString(ctx, why);
            LOG_ERROR("scene script %s: %s", s.label.c_str(), str ? str : "rejected");
            if (str) JS_FreeCString(ctx, str);
            JS_FreeValue(ctx, why);
            JS_FreeValue(ctx, r);
            return false;
        }
        JS_FreeValue(ctx, r);
        JSValue ns = JS_GetModuleNamespace(ctx, mod);
        auto    fn_or_undef = [&](const char* name) {
            JSValue v = JS_GetPropertyStr(ctx, ns, name);
            if (JS_IsFunction(ctx, v)) return v;
            JS_FreeValue(ctx, v);
            return JS_UNDEFINED;
        };
        s.update = fn_or_undef("update");
        s.init   = fn_or_undef("init");
        s.apply  = fn_or_undef("applyUserProperties");
        s.ns     = ns;
        return true;
    }

    // Calls fn(arg) with a time budget; a script that keeps failing is switched off. The budget
    // only exists to stop runaway loops, so it is generous (the render thread can be preempted).
    bool Call(Script& s, JSValueConst fn, JSValue arg, Value* result) {
        Arm(250);
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        JS_FreeValue(ctx, arg);
        if (JS_IsException(r)) {
            const auto why = TakeException();
            if (++s.errors <= 3) LOG_ERROR("scene script %s: %s", s.label.c_str(), why.c_str());
            if (s.errors >= 30) {
                LOG_ERROR("scene script %s: disabled after repeated errors", s.label.c_str());
                s.broken = true;
            }
            return false;
        }
        bool ok = result ? FromJS(r, *result) : true;
        JS_FreeValue(ctx, r);
        return ok;
    }

    // Timeline events ({"events": [{"frame", "name"}]}) go to animationEvent(event, value) of
    // every script on the timeline's owner (in WE a layer's scripts all see its events)
    void DispatchAnimationEvents() {
        JSValue     global = JS_GetGlobalObject(ctx);
        JSValue     fn     = JS_GetPropertyStr(ctx, global, "__mural_anim_take");
        JSValue     r      = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
        std::string text;
        if (JS_IsString(r)) {
            const char* str = JS_ToCString(ctx, r);
            if (str) text = str;
            if (str) JS_FreeCString(ctx, str);
        } else if (JS_IsException(r)) {
            TakeException();
        }
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, global);
        if (text.empty()) return;
        const auto fired = nlohmann::json::parse(text, nullptr, false);
        if (! fired.is_array()) return;
        for (const auto& e : fired) {
            const std::string owner = e.value("owner", std::string());
            const std::string evt   = nlohmann::json { { "name", e.value("name", std::string()) },
                                                       { "frame", e.value("frame", 0.0) } }
                                        .dump();
            for (auto& s : scripts) {
                if (s.broken || JS_IsUndefined(s.ns) || s.owner != owner) continue;
                JSValue h = JS_GetPropertyStr(ctx, s.ns, "animationEvent");
                if (JS_IsFunction(ctx, h)) {
                    JSValue args[2] = { MakeEvent(evt), ToJS(s.current) };
                    Arm(250);
                    JSValue res = JS_Call(ctx, h, JS_UNDEFINED, 2, args);
                    if (JS_IsException(res)) {
                        const auto why = TakeException();
                        if (++s.errors <= 3) LOG_ERROR("scene script %s: %s", s.label.c_str(), why.c_str());
                    } else if (! JS_IsUndefined(res)) {
                        Value v = s.current;
                        if (FromJS(res, v)) s.current = v;
                    }
                    JS_FreeValue(ctx, res);
                    JS_FreeValue(ctx, args[0]);
                    JS_FreeValue(ctx, args[1]);
                }
                JS_FreeValue(ctx, h);
            }
        }
    }

    JSValue MakeEvent(const std::string& text) {
        JSValue arg = JS_ParseJSON(ctx, text.data(), text.size(), "<event>");
        if (JS_IsException(arg)) {
            TakeException();
            return JS_UNDEFINED;
        }
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue fn     = JS_GetPropertyStr(ctx, global, "__mural_event");
        JSValue r      = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, global);
        JS_FreeValue(ctx, arg);
        if (JS_IsException(r)) {
            TakeException();
            return JS_UNDEFINED;
        }
        return r;
    }

    // Calls an exported event handler (mediaPlaybackChanged, ...) on every script that has one
    // (or only on the scripts of one layer)
    void Dispatch(const char* handler, const nlohmann::json& event, i32 only_layer = -2) {
        const std::string text = event.dump();
        for (auto& s : scripts) {
            if (s.broken || JS_IsUndefined(s.ns)) continue;
            if (only_layer != -2 && s.layer != only_layer) continue;
            JSValue fn = JS_GetPropertyStr(ctx, s.ns, handler);
            if (JS_IsFunction(ctx, fn)) {
                JSValue arg = MakeEvent(text);
                if (! JS_IsUndefined(arg)) Call(s, fn, arg, nullptr);
            }
            JS_FreeValue(ctx, fn);
        }
    }

    // Is the world point inside this layer's quad (its node transform, rotation included)?
    bool Hit(const Layer& l, const std::array<double, 2>& world) {
        if (! l.init.node || l.init.size[0] <= 0 || l.init.size[1] <= 0 || ! l.visible) return false;
        l.init.node->UpdateTrans();
        const Eigen::Matrix4d m = l.init.node->ModelTrans();
        const auto            lu = m.fullPivLu();
        if (! lu.isInvertible()) return false;
        const Eigen::Vector4d local = lu.solve(Eigen::Vector4d(world[0], world[1], 0.0, 1.0));
        return std::abs(local.x()) <= l.init.size[0] / 2.0 && std::abs(local.y()) <= l.init.size[1] / 2.0;
    }

    // cursorEnter / cursorLeave / cursorMove / cursorDown / cursorUp / cursorClick for the
    // layers that have scripts handling them
    void PollCursor(const std::array<double, 2>* world, std::array<float, 2> mouse01, std::array<float, 2> screen) {
        std::vector<std::pair<float, float>> clicks;
        {
            std::lock_guard<std::mutex> lk(g_click_mutex);
            clicks.swap(g_clicks);
        }
        if (! world) return;
        const nlohmann::json event = {
            { "worldPosition", { { "x", (*world)[0] }, { "y", (*world)[1] }, { "z", 0 } } },
            { "screenPosition", { { "x", mouse01[0] * screen[0] }, { "y", mouse01[1] * screen[1] } } },
        };
        std::vector<char> has_handler(layers.size(), 0);
        for (auto& s : scripts) {
            if (s.broken || JS_IsUndefined(s.ns) || s.layer < 0) continue;
            for (const char* h : { "cursorEnter", "cursorLeave", "cursorMove", "cursorDown", "cursorUp", "cursorClick" }) {
                JSValue fn = JS_GetPropertyStr(ctx, s.ns, h);
                if (JS_IsFunction(ctx, fn)) has_handler[(usize)s.layer] = 1;
                JS_FreeValue(ctx, fn);
            }
        }
        for (usize i = 0; i < layers.size(); i++) {
            if (! has_handler[i]) continue;
            auto&      l   = layers[i];
            const bool hit = Hit(l, *world);
            if (hit != l.hovered) Dispatch(hit ? "cursorEnter" : "cursorLeave", event, (i32)i);
            else if (hit) Dispatch("cursorMove", event, (i32)i);
            l.hovered = hit;
            if (hit && ! clicks.empty()) {
                Dispatch("cursorDown", event, (i32)i);
                Dispatch("cursorUp", event, (i32)i);
                Dispatch("cursorClick", event, (i32)i);
            }
        }
    }

    void PollMedia() {
        std::string json;
        {
            std::lock_guard<std::mutex> lk(g_media_mutex);
            if (g_media_version == media_seen) return;
            media_seen = g_media_version;
            json       = g_media_json;
        }
        nlohmann::json now = nlohmann::json::parse(json, nullptr, false);
        if (! now.is_object()) return;
        auto get = [&](const nlohmann::json& j, const char* k, nlohmann::json d) {
            auto it = j.find(k);
            return it == j.end() ? d : *it;
        };
        const bool first = media_last.empty();
        if (first) Dispatch("mediaStatusChanged", { { "enabled", true } });
        const auto state = get(now, "state", "stopped");
        if (first || state != get(media_last, "state", "")) {
            const int code = state == "playing" ? 1 : state == "paused" ? 2 : 0;
            Dispatch("mediaPlaybackChanged", { { "state", code } });
        }
        static const char* keys[] = { "title", "artist", "album", "albumArtist", "genres" };
        bool props_changed = first;
        for (auto* k : keys) props_changed |= get(now, k, "") != get(media_last, k, "");
        if (props_changed) {
            Dispatch("mediaPropertiesChanged",
                     { { "title", get(now, "title", "") },
                       { "artist", get(now, "artist", "") },
                       { "albumTitle", get(now, "album", "") },
                       { "albumArtist", get(now, "albumArtist", "") },
                       { "subTitle", "" },
                       { "genres", get(now, "genres", nlohmann::json::array()) },
                       { "contentType", "music" } });
        }
        // album art colours (MediaWatcher works them out from the cover)
        const auto thumb      = get(now, "thumbnail", nlohmann::json::object());
        const auto thumb_last = get(media_last, "thumbnail", nlohmann::json::object());
        if (first || props_changed || thumb != thumb_last) {
            const bool has = thumb.is_object() && thumb.contains("primaryColor");
            nlohmann::json ev { { "hasThumbnail", has } };
            for (const char* k : { "primaryColor", "secondaryColor", "tertiaryColor", "textColor",
                                   "highContrastColor" })
                ev[k] = has && thumb.contains(k) ? thumb.at(k)
                                                 : nlohmann::json(std::string(k) == "textColor" ||
                                                                          std::string(k) == "highContrastColor"
                                                                      ? "1 1 1"
                                                                      : "0 0 0");
            Dispatch("mediaThumbnailChanged", ev);
        }
        if (first || get(now, "position", 0) != get(media_last, "position", 0) ||
            get(now, "duration", 0) != get(media_last, "duration", 0)) {
            Dispatch("mediaTimelineChanged",
                     { { "position", get(now, "position", 0) }, { "duration", get(now, "duration", 0) } });
        }
        media_last = std::move(now);
    }

    // The property's value from its timeline (added to the stored value when relative)
    void ApplyTimeline(Script& s) {
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue fn     = JS_GetPropertyStr(ctx, global, "__mural_anim_value");
        JSValue arg    = JS_NewInt32(ctx, s.anim_index);
        JSValue r      = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, global);
        if (JS_IsException(r)) {
            TakeException();
            return;
        }
        std::array<double, 4> v { 0, 0, 0, 0 };
        uint32_t              n = 0;
        if (JS_IsArray(r)) {
            JSValue len = JS_GetPropertyStr(ctx, r, "length");
            JS_ToUint32(ctx, &n, len);
            JS_FreeValue(ctx, len);
            n = std::min<uint32_t>(n, 4);
            for (uint32_t i = 0; i < n; i++) {
                JSValue e = JS_GetPropertyUint32(ctx, r, i);
                JS_ToFloat64(ctx, &v[i], e);
                JS_FreeValue(ctx, e);
            }
        }
        JS_FreeValue(ctx, r);
        if (n == 0) return;
        if (s.anim_degrees)
            for (auto& x : v) x *= kDegPerRad;
        Value out = s.base;
        if (out.kind == Value::Kind::Bool) {
            out.b = s.anim_relative ? (s.base.b || v[0] >= 0.5) : v[0] >= 0.5;
        } else if (out.kind == Value::Kind::Vec) {
            for (uint32_t i = 0; i < 4; i++) {
                const double t = n == 1 ? v[0] : (i < n ? v[i] : 0.0);
                if (i >= (uint32_t)std::max(out.dims, 1)) break;
                out.v[i] = s.anim_relative ? s.base.v[i] + t : t;
            }
        } else {
            out.kind = Value::Kind::Num;
            out.v[0] = s.anim_relative ? s.base.v[0] + v[0] : v[0];
        }
        s.current = out;
    }

    // the layer's live value of the script's property (what thisLayer.<prop> = ... set)
    void ReadLayerValue(Script& s) {
        const auto& l  = layers[(usize)s.layer];
        auto        v3 = [&](const std::array<float, 3>& src) {
            s.current.kind = Value::Kind::Vec;
            s.current.dims = 3;
            for (usize k = 0; k < 3; k++) s.current.v[k] = src[k];
        };
        switch (s.prop) {
        case LayerProp::Origin: v3(l.origin); break;
        case LayerProp::Scale: v3(l.scale); break;
        case LayerProp::Angles: v3(l.angles); break;
        case LayerProp::Color: v3(l.color); break;
        case LayerProp::Visible:
            s.current.kind = Value::Kind::Bool;
            s.current.b    = l.visible;
            break;
        case LayerProp::Alpha:
            s.current.kind = Value::Kind::Num;
            s.current.v[0] = l.alpha;
            break;
        default: break;
        }
    }

    void ApplyLayerValue(const Script& s) {
        auto& l = layers[(usize)s.layer];
        auto  v3 = [&](std::array<float, 3>& dst) {
            if (s.current.kind == Value::Kind::Vec)
                for (usize k = 0; k < 3; k++) dst[k] = (float)s.current.v[k];
            else if (s.current.kind == Value::Kind::Num) dst.fill((float)s.current.v[0]);
        };
        switch (s.prop) {
        case LayerProp::Origin:
            v3(l.origin);
            l.dirty_transform = true;
            break;
        case LayerProp::Scale:
            v3(l.scale);
            l.dirty_transform = true;
            break;
        case LayerProp::Angles:
            v3(l.angles);
            l.dirty_transform = true;
            break;
        case LayerProp::Visible:
            l.visible = s.current.kind == Value::Kind::Bool ? s.current.b : s.current.v[0] != 0;
            break;
        case LayerProp::Alpha:
            l.alpha       = (float)s.current.v[0];
            l.dirty_alpha = true;
            break;
        case LayerProp::Color:
            v3(l.color);
            l.dirty_alpha = true;
            break;
        case LayerProp::Text:
            if (s.current.kind == Value::Kind::Str) l.text = s.current.s;
            else if (s.current.kind == Value::Kind::Num) {
                std::ostringstream o;
                o << s.current.v[0];
                l.text = o.str();
            }
            if (l.init.textTarget) *l.init.textTarget = l.text;
            break;
        case LayerProp::PointSize:
            if (l.init.pointsizeTarget && s.current.kind == Value::Kind::Num && s.current.v[0] > 0)
                *l.init.pointsizeTarget = (float)s.current.v[0];
            break;
        }
    }

    void ApplyToNodes() {
        for (auto& l : layers) {
            SceneNode* node = l.init.node;
            if (! node) continue;
            if (l.dirty_transform) {
                node->SetTranslate(Eigen::Vector3f(l.origin[0], l.origin[1], l.origin[2]) + l.offset);
                node->SetScale(Eigen::Vector3f(l.scale[0], l.scale[1], l.scale[2]));
                node->SetRotation(Eigen::Vector3f((float)(l.angles[0] / kDegPerRad),
                                                  (float)(l.angles[1] / kDegPerRad),
                                                  (float)(l.angles[2] / kDegPerRad)));
                node->MarkDirty();
                l.dirty_transform = false;
            }
            node->SetVisible(l.visible);
            if (l.dirty_alpha) {
                auto& list = alpha_uniforms[node];
                list       = { { "g_Alpha", { l.alpha } },
                               { "g_UserAlpha", { l.alpha } },
                               { "g_Color", { l.color[0], l.color[1], l.color[2] } },
                               { "g_Color4", { l.color[0], l.color[1], l.color[2], l.alpha } } };
                l.dirty_alpha = false;
            }
        }
    }

    void PublishUniforms() {
        uniforms.clear();
        for (auto& s : scripts) {
            if (! s.uniform || ! s.node) continue;
            std::vector<float> values;
            if (s.current.kind == Value::Kind::Vec)
                for (int k = 0; k < s.current.dims; k++) values.push_back((float)s.current.v[(usize)k]);
            else if (s.current.kind == Value::Kind::Bool) values.push_back(s.current.b ? 1.0f : 0.0f);
            else if (s.current.kind == Value::Kind::Num) values.push_back((float)s.current.v[0]);
            if (! values.empty()) uniforms[s.node].emplace_back(s.uniform_name, std::move(values));
        }
        for (auto& [node, list] : alpha_uniforms) {
            auto& dst = uniforms[node];
            dst.insert(dst.end(), list.begin(), list.end());
        }
    }
};

WPSceneScriptHost::WPSceneScriptHost(): m(std::make_unique<Impl>()) {}
WPSceneScriptHost::~WPSceneScriptHost() = default;

i32 WPSceneScriptHost::AddLayer(const LayerInit& init) {
    Impl::Layer l;
    l.init    = init;
    l.origin  = init.origin;
    l.scale   = init.scale;
    l.angles  = { (float)(init.angles[0] * kDegPerRad),
                  (float)(init.angles[1] * kDegPerRad),
                  (float)(init.angles[2] * kDegPerRad) };
    l.visible = init.visible;
    l.alpha   = init.alpha;
    l.color   = init.color;
    l.text    = init.text;
    if (init.node) {
        l.offset = init.node->Translate() -
                   Eigen::Vector3f(init.origin[0], init.origin[1], init.origin[2]);
    }
    const i32 index = (i32)m->layers.size();
    m->layers.push_back(std::move(l));
    if (! init.name.empty() && ! m->by_name.count(init.name)) m->by_name[init.name] = index;
    if (init.id != 0) m->by_id[init.id] = index;
    return index;
}

bool WPSceneScriptHost::HasScripts() const { return ! m->scripts.empty(); }

std::map<i32, std::string> WPSceneScriptHost::FontOverrides() const { return m->fonts; }

void WPSceneScriptHost::AddLayerPool(const std::string& path, std::vector<i32> layers) {
    auto& dst = m->pools[path];
    dst.insert(dst.end(), layers.begin(), layers.end());
}

void WPSceneScriptHost::SetAnimLayers(i32 layer, AnimLayerApi api) {
    if (layer >= 0) m->anim_layers[layer] = std::move(api);
}

i32 WPSceneScriptHost::FindLayerById(i32 id) const {
    auto it = m->by_id.find(id);
    return it == m->by_id.end() ? -1 : it->second;
}

namespace
{
nlohmann::json ResolveScriptProps(const nlohmann::json& property, const WPUserProperties& props) {
    nlohmann::json out = nlohmann::json::object();
    auto           it  = property.find("scriptproperties");
    if (it == property.end() || ! it->is_object()) return out;
    for (const auto& item : it->items()) {
        out[item.key()] = props.ResolveValue(item.value());
    }
    return out;
}

Value InitialValue(const nlohmann::json& property, bool vector_target, bool text_target) {
    Value v;
    auto  it = property.find("value");
    if (it == property.end()) return v;
    if (it->is_boolean()) {
        v.kind = Value::Kind::Bool;
        v.b    = it->get<bool>();
    } else if (it->is_number()) {
        v.kind = vector_target ? Value::Kind::Vec : Value::Kind::Num;
        v.v.fill(it->get<double>());
        v.dims = 3;
    } else if (it->is_string()) {
        const auto& s = it->get_ref<const std::string&>();
        if (text_target) {
            v.kind = Value::Kind::Str;
            v.s    = s;
        } else {
            auto f = ParseFloats(s);
            if (f.size() >= 2 || vector_target) {
                v.kind = Value::Kind::Vec;
                v.dims = vector_target ? 3 : (int)std::min<usize>(f.size(), 4);
                for (usize i = 0; i < f.size() && i < 4; i++) v.v[i] = f[i];
            } else if (f.size() == 1) {
                v.kind = Value::Kind::Num;
                v.v[0] = f[0];
            } else {
                v.kind = Value::Kind::Str;
                v.s    = s;
            }
        }
    }
    return v;
}
} // namespace

void WPSceneScriptHost::AddLayerScript(i32 layer, LayerProp prop, const nlohmann::json& property,
                                       const WPUserProperties& props) {
    if (layer < 0 || ! property.is_object()) return;
    auto       src     = property.find("script");
    const bool has_src = src != property.end() && src->is_string();
    const bool has_anim =
        property.contains("animation") && property.at("animation").is_object();
    if (! has_src && ! has_anim) return;
    Impl::Script s;
    s.layer  = layer;
    s.prop   = prop;
    s.owner  = "L" + std::to_string(layer);
    s.source = has_src ? src->get<std::string>() : std::string();
    if (has_anim) {
        s.anim          = property.at("animation");
        s.anim_relative = s.anim.value("relative", false);
        s.anim_degrees  = prop == LayerProp::Angles;
    }
    s.props  = ResolveScriptProps(property, props);
    const bool vec = prop == LayerProp::Origin || prop == LayerProp::Scale ||
                     prop == LayerProp::Angles || prop == LayerProp::Color;
    s.current = InitialValue(property, vec, prop == LayerProp::Text);
    if (prop == LayerProp::Angles && s.current.kind == Value::Kind::Vec) {
        for (auto& d : s.current.v) d *= kDegPerRad; // scene.json stores radians
    }
    if (prop == LayerProp::Visible && s.current.kind == Value::Kind::None) {
        s.current.kind = Value::Kind::Bool;
        s.current.b    = true;
    }
    static const std::array<const char*, 8> keys { "origin", "scale", "angles", "visible",
                                                   "alpha",  "color", "text",   "pointsize" };
    s.key  = keys[(usize)prop];
    s.base = s.current;
    m->scripts.push_back(std::move(s));
}

void WPSceneScriptHost::AddChannel(i32 layer, const std::string& key, const nlohmann::json& property,
                                   ChannelKind kind, ChannelSink sink, const WPUserProperties& props,
                                   const std::string& owner) {
    if (! property.is_object() || ! sink) return;
    auto       src      = property.find("script");
    const bool has_src  = src != property.end() && src->is_string();
    const bool has_anim = property.contains("animation") && property.at("animation").is_object();
    if (! has_src && ! has_anim) return;
    Impl::Script s;
    s.layer  = layer;
    s.key    = key;
    s.owner  = owner.empty() ? "C" + std::to_string(m->scripts.size()) : owner;
    s.source = has_src ? src->get<std::string>() : std::string();
    s.props  = ResolveScriptProps(property, props);
    s.current = InitialValue(property, kind == ChannelKind::Vec3, false);
    if (kind == ChannelKind::Bool && s.current.kind == Value::Kind::None) {
        s.current.kind = Value::Kind::Bool;
        s.current.b    = true;
    }
    if (kind == ChannelKind::Num && s.current.kind == Value::Kind::None) {
        s.current.kind = Value::Kind::Num;
    }
    if (has_anim) {
        s.anim          = property.at("animation");
        s.anim_relative = s.anim.value("relative", false);
    }
    s.base = s.current;
    s.sink = [sink](const Value& v) {
        std::array<double, 4> d { v.v[0], v.v[1], v.v[2], v.v[3] };
        int                   n = v.kind == Value::Kind::Vec ? v.dims : 1;
        if (v.kind == Value::Kind::Bool) d[0] = v.b ? 1.0 : 0.0;
        sink(d.data(), n);
    };
    m->scripts.push_back(std::move(s));
}

void WPSceneScriptHost::AddUniformScript(SceneNode* node, i32 layer, const std::string& uniform,
                                         const nlohmann::json& property,
                                         const WPUserProperties& props) {
    if (! node || ! property.is_object()) return;
    auto       src      = property.find("script");
    const bool has_src  = src != property.end() && src->is_string();
    const bool has_anim = property.contains("animation") && property.at("animation").is_object();
    if (! has_src && ! has_anim) return;
    Impl::Script s;
    s.uniform      = true;
    s.node         = node;
    s.layer        = layer;
    s.uniform_name = uniform;
    s.key          = uniform;
    s.owner        = layer >= 0 ? "L" + std::to_string(layer) : "U" + std::to_string(m->scripts.size());
    s.source       = has_src ? src->get<std::string>() : std::string();
    if (has_anim) {
        s.anim          = property.at("animation");
        s.anim_relative = s.anim.value("relative", false);
    }
    s.props        = ResolveScriptProps(property, props);
    s.current      = InitialValue(property, false, false);
    if (s.current.kind == Value::Kind::None) {
        s.current.kind = Value::Kind::Num;
    }
    s.base = s.current;
    m->scripts.push_back(std::move(s));
}

void WPSceneScriptHost::SetUserProperties(const nlohmann::json& all) {
    if (all.is_object()) m->user_props = all;
}

bool WPSceneScriptHost::Start(std::array<float, 2> ortho) {
    if (m->started) return ! m->failed;
    m->started = true;
    if (m->scripts.empty()) return true;
    if (! m->Boot()) {
        m->failed = true;
        return false;
    }
    {
        // canvas size = the scene's own resolution
        JSValue global = JS_GetGlobalObject(m->ctx);
        JSValue engine = JS_GetPropertyStr(m->ctx, global, "engine");
        Value   canvas;
        canvas.kind = Value::Kind::Vec;
        canvas.dims = 2;
        canvas.v    = { ortho[0], ortho[1], 0, 0 };
        JS_SetPropertyStr(m->ctx, engine, "canvasSize", m->ToJS(canvas));
        JS_FreeValue(m->ctx, engine);
        JS_FreeValue(m->ctx, global);
    }
    m->SetUserPropsGlobal();

    for (auto& s : m->scripts) {
        if (! s.anim.is_object()) continue;
        const std::string text = s.anim.dump();
        JSValue           global = JS_GetGlobalObject(m->ctx);
        JSValue           fn     = JS_GetPropertyStr(m->ctx, global, "__mural_anim_add");
        std::array<JSValue, 3> args { JS_NewString(m->ctx, text.c_str()),
                                      JS_NewString(m->ctx, s.owner.c_str()),
                                      JS_NewString(m->ctx, s.key.c_str()) };
        JSValue r = JS_Call(m->ctx, fn, JS_UNDEFINED, 3, args.data());
        int32_t idx = -1;
        if (! JS_IsException(r)) JS_ToInt32(m->ctx, &idx, r);
        else m->TakeException();
        s.anim_index = idx;
        for (auto& a : args) JS_FreeValue(m->ctx, a);
        JS_FreeValue(m->ctx, r);
        JS_FreeValue(m->ctx, fn);
        JS_FreeValue(m->ctx, global);
    }
    if (! m->pools.empty()) {
        nlohmann::json pj = nlohmann::json::object();
        for (const auto& [path, list] : m->pools) pj[path] = list;
        m->SetGlobalJson("__mural_pools", pj);
    }
    usize ok = 0;
    for (usize i = 0; i < m->scripts.size(); i++) {
        auto& s = m->scripts[i];
        if (s.source.empty()) {
            ok++;
            continue;
        }
        if (! m->Compile(s, i)) {
            s.broken = true;
            continue;
        }
        ok++;
    }
    // init(value), then applyUserProperties with every current value (as on load in Windows)
    for (auto& s : m->scripts) {
        if (s.broken || JS_IsUndefined(s.init)) continue;
        Value r;
        if (m->Call(s, s.init, m->ToJS(s.current), &r) && r.kind != Value::Kind::None)
            s.current = r;
        else if (! s.uniform && s.layer >= 0 && ! s.sink)
            // Mural: init() that returns nothing may still set the property through thisLayer
            // (a media player hiding itself until something plays): keep what it set
            m->ReadLayerValue(s);
    }
    for (auto& s : m->scripts) {
        if (s.broken || JS_IsUndefined(s.apply)) continue;
        JSValue global = JS_GetGlobalObject(m->ctx);
        JSValue props  = JS_GetPropertyStr(m->ctx, global, "__mural_user");
        JS_FreeValue(m->ctx, global);
        m->Call(s, s.apply, props, nullptr);
    }
    for (auto& s : m->scripts) {
        if (s.sink) s.sink(s.current);
        else if (! s.uniform && s.layer >= 0) m->ApplyLayerValue(s);
    }
    m->ApplyToNodes();
    m->PublishUniforms();
    LOG_INFO("scene scripts: %zu of %zu running", ok, m->scripts.size());
    return true;
}

void WPSceneScriptHost::PrimeText() {
    if (! m->ctx || m->failed) return;
    for (auto& s : m->scripts) {
        if (s.broken || s.uniform || JS_IsUndefined(s.update)) continue;
        if (s.prop != LayerProp::Text && s.prop != LayerProp::PointSize) continue;
        Value next = s.current;
        if (m->Call(s, s.update, m->ToJS(s.current), &next)) s.current = next;
        m->ApplyLayerValue(s);
    }
}

bool WPSceneScriptHost::WantsAudio() const {
    if (! m->ctx) return false;
    JSValue global = JS_GetGlobalObject(m->ctx);
    JSValue v      = JS_GetPropertyStr(m->ctx, global, "__mural_wants_audio");
    const bool w   = JS_ToBool(m->ctx, v);
    JS_FreeValue(m->ctx, v);
    JS_FreeValue(m->ctx, global);
    return w;
}

void WPSceneScriptHost::Update(double frametime, double runtime, std::array<float, 2> mouse01,
                               std::array<float, 2> screen, const Audio* audio,
                               const std::array<double, 2>* cursorWorld) {
    if (! m->started || m->failed || ! m->ctx) return;
    JS_UpdateStackTop(m->rt);
    JSContext* ctx = m->ctx;
    {
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue engine = JS_GetPropertyStr(ctx, global, "engine");
        JS_SetPropertyStr(ctx, engine, "frametime", JS_NewFloat64(ctx, std::clamp(frametime, 1e-4, 0.25)));
        JS_SetPropertyStr(ctx, engine, "runtime", JS_NewFloat64(ctx, runtime));
        const auto now = std::time(nullptr);
        std::tm    t {};
        localtime_r(&now, &t);
        JS_SetPropertyStr(
            ctx, engine, "timeOfDay",
            JS_NewFloat64(ctx, ((t.tm_hour * 60 + t.tm_min) * 60 + t.tm_sec) / 86400.0));
        Value res;
        res.kind = Value::Kind::Vec;
        res.dims = 2;
        res.v    = { screen[0], screen[1], 0, 0 };
        JS_SetPropertyStr(ctx, engine, "screenResolution", m->ToJS(res));
        JS_FreeValue(ctx, engine);

        JSValue input = JS_GetPropertyStr(ctx, global, "input");
        JSValue canvas_v;
        {
            JSValue e  = JS_GetPropertyStr(ctx, global, "engine");
            canvas_v   = JS_GetPropertyStr(ctx, e, "canvasSize");
            JS_FreeValue(ctx, e);
        }
        double cw = 1920, ch = 1080;
        {
            JSValue x = JS_GetPropertyStr(ctx, canvas_v, "x"), y = JS_GetPropertyStr(ctx, canvas_v, "y");
            JS_ToFloat64(ctx, &cw, x);
            JS_ToFloat64(ctx, &ch, y);
            JS_FreeValue(ctx, x);
            JS_FreeValue(ctx, y);
        }
        JS_FreeValue(ctx, canvas_v);
        Value world;
        world.kind = Value::Kind::Vec;
        world.dims = 3;
        world.v    = { cursorWorld ? (*cursorWorld)[0] : mouse01[0] * cw,
                       cursorWorld ? (*cursorWorld)[1] : (1.0 - mouse01[1]) * ch, 0, 0 };
        JS_SetPropertyStr(ctx, input, "cursorWorldPosition", m->ToJS(world));
        Value scr;
        scr.kind = Value::Kind::Vec;
        scr.dims = 2;
        scr.v    = { mouse01[0] * screen[0], mouse01[1] * screen[1], 0, 0 };
        JS_SetPropertyStr(ctx, input, "cursorScreenPosition", m->ToJS(scr));
        JS_FreeValue(ctx, input);

        if (audio) {
            JSValue arr = JS_NewArray(ctx);
            uint32_t k  = 0;
            auto put    = [&](const float* p, int n) {
                for (int i = 0; i < n; i++) JS_SetPropertyUint32(ctx, arr, k++, JS_NewFloat64(ctx, p ? p[i] : 0.0));
            };
            put(audio->left16, 16);
            put(audio->right16, 16);
            put(audio->left32, 32);
            put(audio->right32, 32);
            put(audio->left64, 64);
            put(audio->right64, 64);
            JSValue fn = JS_GetPropertyStr(ctx, global, "__mural_audio");
            m->Arm(250);
            JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arr);
            if (JS_IsException(r)) m->TakeException();
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, fn);
            JS_FreeValue(ctx, arr);
        }
        JSValue tick = JS_GetPropertyStr(ctx, global, "__mural_tick");
        m->Arm(250);
        JSValue r = JS_Call(ctx, tick, JS_UNDEFINED, 0, nullptr);
        if (JS_IsException(r)) m->TakeException();
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, tick);
        m->DispatchAnimationEvents();
        JS_FreeValue(ctx, global);
    }

    m->PollMedia();
    m->PollCursor(cursorWorld, mouse01, screen);
    for (auto& s : m->scripts) {
        if (s.broken) continue;
        if (s.anim_index >= 0) m->ApplyTimeline(s);
        else if (JS_IsUndefined(s.update)) continue;
        if (! JS_IsUndefined(s.update)) {
            Value next = s.current;
            if (m->Call(s, s.update, m->ToJS(s.current), &next)) s.current = next;
        }
        if (s.sink) s.sink(s.current);
        else if (! s.uniform && s.layer >= 0) m->ApplyLayerValue(s);
    }
    m->RunJobs();
    m->ApplyToNodes();
    m->PublishUniforms();

    static const bool debug = std::getenv("MURAL_SCRIPT_DEBUG") != nullptr;
    static int        frame = 0;
    if (debug && (frame++ % 30) == 0) {
        int shown = 0;
        for (const auto& s : m->scripts) {
            if (! s.uniform || shown++ > 3) continue;
            LOG_INFO("frame %d script value %s = %g %g %g", frame, s.label.c_str(), s.current.v[0], s.current.v[1], s.current.v[2]);
        }
    }
}

const WPSceneScriptHost::UniformList* WPSceneScriptHost::UniformsFor(SceneNode* node) const {
    auto it = m->uniforms.find(node);
    return it == m->uniforms.end() ? nullptr : &it->second;
}

void WPSceneScriptHost::SetCamera(const std::array<double, 9>& cam) {
    if (! m->started || m->failed || ! m->ctx) return;
    JSContext* ctx    = m->ctx;
    JSValue    global = JS_GetGlobalObject(ctx);
    JSValue    arr    = JS_NewArray(ctx);
    for (uint32_t i = 0; i < 9; i++) JS_SetPropertyUint32(ctx, arr, i, JS_NewFloat64(ctx, cam[i]));
    JS_SetPropertyStr(ctx, global, "__mural_cam", arr);
    JS_FreeValue(ctx, global);
}

bool WPSceneScriptHost::TakeCameraOverride(std::array<double, 9>& cam) {
    if (! m->started || m->failed || ! m->ctx) return false;
    JSContext* ctx    = m->ctx;
    JSValue    global = JS_GetGlobalObject(ctx);
    JSValue    fn     = JS_GetPropertyStr(ctx, global, "__mural_cam_take");
    JSValue    r      = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
    bool       got    = false;
    if (JS_IsException(r)) {
        m->TakeException();
    } else if (JS_IsArray(r)) {
        got = true;
        for (uint32_t i = 0; i < 9; i++) {
            JSValue v = JS_GetPropertyUint32(ctx, r, i);
            double  d = 0;
            if (JS_ToFloat64(ctx, &d, v) < 0 || ! std::isfinite(d)) got = false;
            cam[i] = d;
            JS_FreeValue(ctx, v);
        }
    }
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, global);
    return got;
}
