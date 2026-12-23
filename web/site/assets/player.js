// SPDX-License-Identifier: MIT
//
// A small A/B audio player shared by the listening demo and the transcoder.
//
// It drives one transport bar (play button, seek slider, time, "now playing")
// and any number of audio sources grouped by recording: picking another
// version of the recording that is playing carries on from the same moment,
// for quick comparison; picking another recording starts from the top.
// It keeps the audio elements of one recording at a time: picking another
// recording releases the others' (a browser gives a page only a few
// connections to a server, and a paused element can hold one open).
//
//   const player = new ABPlayer(document.querySelector(".transport"));
//   player.onselect = (group, key) => { ... highlight the chosen button ... };
//   player.select({ group: "song", key: "fkc-2k", url: "a/fkc-2k.webm",
//                   title: "Song", subtitle: "fkc 2 kbit/s" });
//
// The bar's markup: an element containing button.play, input.seek[type=range],
// .time and .now (see the pages that use it).

const ICON_PLAY = '<svg viewBox="0 0 16 16" aria-hidden="true"><path d="M4 2.5v11l9.5-5.5z"/></svg>';
const ICON_PAUSE = '<svg viewBox="0 0 16 16" aria-hidden="true"><path d="M3.5 2.5h3v11h-3zM9.5 2.5h3v11h-3z"/></svg>';

/** "m:ss" for a time in seconds. */
export const formatTime = s =>
  Number.isFinite(s) ? Math.floor(s / 60) + ":" + String(Math.floor(s % 60)).padStart(2, "0") : "0:00";

export class ABPlayer {
  constructor(bar) {
    this.bar = bar;
    this.playBtn = bar.querySelector(".play");
    this.seek = bar.querySelector(".seek");
    this.timeEl = bar.querySelector(".time");
    this.nowEl = bar.querySelector(".now");
    this.audios = new Map();          // url -> HTMLAudioElement, of the current recording
    this.groups = new Map();          // url -> the group its element was made for
    this.cur = null;                  // { group, key, audio }
    this.dragging = false;
    this.onselect = null;             // (group, key) after every select
    this.ontime = null;               // (seconds) while playing and after seeks
    this.onempty = null;              // play pressed with nothing selected (else the button is disabled)

    this.playBtn.addEventListener("click", () => this.toggle());
    this.seek.addEventListener("input", () => {
      this.dragging = true;
      const a = this.audio;
      if (a?.duration) this.showTime(this.seek.value / 1000 * a.duration);
    });
    this.seek.addEventListener("change", () => {
      this.dragging = false;
      const a = this.audio;
      if (a?.duration) this.seekTo(this.seek.value / 1000 * a.duration);
    });
    this.showState();
  }

  /** The element playing now (or paused), or null. */
  get audio() { return this.cur?.audio || null; }
  get group() { return this.cur?.group ?? null; }
  get key() { return this.cur?.key ?? null; }

  // One audio element per URL, created on first use and kept while its group
  // is the current one, so that switching back and forth is instant.
  audioFor(url, group) {
    let a = this.audios.get(url);
    this.groups.set(url, group);
    if (!a) {
      a = new Audio();
      a.preload = "metadata";
      a.src = url;
      const mine = () => a === this.audio;
      a.addEventListener("timeupdate", () => mine() && this.showTime());
      a.addEventListener("loadedmetadata", () => mine() && this.showTime());
      for (const ev of ["play", "pause", "ended"])
        a.addEventListener(ev, () => mine() && this.showState());
      this.audios.set(url, a);
    }
    return a;
  }

  /**
   * Starts loading the headers of these URLs of a group. Only for blob URLs
   * (the transcoder): with files from a server, many elements loading at once
   * can stall Firefox (see demo.js).
   */
  prepare(urls, group) {
    for (const u of urls) this.audioFor(u, group);
  }

  /** Drops the element of a URL (call before revoking a blob URL). */
  forget(url) {
    const a = this.audios.get(url);
    if (!a) return;
    if (a === this.audio) { a.pause(); this.cur = null; this.showState(); this.showTime(0); }
    this.release(url);
  }

  // Stops an element's download and frees its connection.
  release(url) {
    const a = this.audios.get(url);
    a.pause();
    a.removeAttribute("src");
    a.load();
    this.audios.delete(url);
    this.groups.delete(url);
  }

  /**
   * Plays a version. Same group as now: carry on from the same moment, in
   * the same play/pause state. Selecting what is already selected toggles
   * play/pause. Another group: start at 0 and play (autoplay = true).
   */
  select({ group, key, url, title = "", subtitle = "", autoplay = true }) {
    const prev = this.cur;
    if (prev && prev.group === group && prev.key === key && prev.audio === this.audios.get(url)) {
      this.toggle();
      return;
    }
    const same = prev && prev.group === group;
    const at = same ? prev.audio.currentTime : 0;
    const play = same ? !prev.audio.paused : autoplay;
    prev?.audio.pause();
    const a = this.audioFor(url, group);
    if (!same) for (const [u, g] of this.groups) if (g !== group) this.release(u);
    a.preload = "auto";
    this.cur = { group, key, audio: a };
    // a seek before the metadata has loaded is dropped, so wait for it
    const go = () => {
      if (this.audio !== a) return;
      if (Math.abs(a.currentTime - at) > 0.01) a.currentTime = at;
      if (play) a.play().catch(() => this.showState());
      this.showTime();
    };
    if (a.readyState >= 1) go(); else a.addEventListener("loadedmetadata", go, { once: true });
    if (this.nowEl) {
      this.nowEl.replaceChildren();
      const b = document.createElement("b"), s = document.createElement("span");
      b.textContent = title;
      s.textContent = subtitle;
      this.nowEl.append(b, s);
    }
    this.showState();
    this.showTime(at);
    this.onselect?.(group, key);
  }

  toggle() {
    const a = this.audio;
    if (!a) {
      this.onempty?.();
      return false;
    }
    if (a.paused) a.play().catch(() => this.showState()); else a.pause();
    return true;
  }

  pause() { this.audio?.pause(); }

  seekTo(t) {
    const a = this.audio;
    if (!a) return;
    a.currentTime = Math.max(0, Math.min(t, a.duration || t));
    this.showTime();
  }
  seekBy(dt) { if (this.audio) this.seekTo(this.audio.currentTime + dt); }

  showState() {
    const playing = this.audio && !this.audio.paused;
    this.playBtn.innerHTML = playing ? ICON_PAUSE : ICON_PLAY;
    this.playBtn.setAttribute("aria-label", playing ? "Pause" : "Play");
    this.playBtn.disabled = !this.audio && !this.onempty;
    if (playing) this.tick();
  }

  // Smooth updates for ontime listeners (timeupdate fires only ~4 times a second).
  tick() {
    if (this.ticking) return;
    this.ticking = true;
    const step = () => {
      const a = this.audio;
      if (!a || a.paused) { this.ticking = false; this.ontime?.(a ? a.currentTime : 0); return; }
      this.ontime?.(a.currentTime);
      requestAnimationFrame(step);
    };
    requestAnimationFrame(step);
  }

  showTime(t) {
    const a = this.audio;
    const now = t ?? (a ? a.currentTime : 0), dur = a?.duration;
    if (!this.dragging && dur) this.seek.value = Math.round(1000 * now / dur);
    if (!a) this.seek.value = 0;
    this.seek.disabled = !a;
    this.timeEl.textContent = formatTime(now) + " / " + formatTime(dur);
    if (t === undefined || !this.dragging) this.ontime?.(now);
  }
}
