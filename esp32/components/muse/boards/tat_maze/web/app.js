/* Virtual P1 browser shell (dic101/puck-lab#22).
 * - Hosts the real C games (Marble Maze, Pin Drop) compiled to WASM via tat_shim.c.
 * - Shell pages (Home/Avatar, ChowGym, Settings) and Snowball physics are honest
 *   browser simulations matching P1's exact 4-page layout from muse_ui.c. */
(() => {
  "use strict";

  const PANEL_W = 368;
  const PANEL_H = 448;
  const PLAYFIELD_PX = 368;
  const PLAYFIELD_Y = 40;
  const DRAG_FULL_PX = 110;
  const CURSOR_DEADZONE_PX = 14;
  const TAP_MOVE_PX = 10;
  const TAP_MAX_MS = 350;
  const SAVE_NAMESPACES = ["tat_maze", "tat_pindrop"];

  // Exact P1 page order (muse_ui.c @ 911a62cc):
  // 0: Games, 1: ChowGym, 2: Home / Avatar (default), 3: Settings
  let currentPage = 2;
  let activeGameIdx = -1;
  let wasmReady = false;
  let Module = null;
  let gamesList = [];

  // Input state (unified for WASM games, Snowball, and Avatar roll)
  let tiltMode = "drag"; // "drag" | "cursor" | "device"
  let targetTilt = { ax: 0, ay: 0, az: 1 };
  let liveTilt = { ax: 0, ay: 0, az: 1 };
  let keySet = new Set();
  let dragActive = false;
  let dragOrigin = { x: 0, y: 0 };
  let dragDownMs = 0;
  let dragMovedMax = 0;
  let meterDragActive = false;
  let meterOrigin = { x: 0, y: 0 };
  let forceFlatFrames = 0; // ensures Marble Maze tap-to-start captures (0, 0) flat neutral

  // Shell states
  let soundEnabled = true;
  let sleeping = false;
  let pttActive = false;
  let pwrHoldTimer = null;
  let pwrDidHold = false;
  let bootDidHold = false;
  let bootHoldTimer = null;
  let avatarRollDeg = 0;
  let avatarBlinkT = 0;
  let lastBest = 1;
  let lastMenuOpen = false;
  let audioCtx = null;

  // Pager swipe state
  let pagerDrag = { active: false, startX: 0, dx: 0 };

  // DOM refs
  const el = {
    pagerTrack: document.getElementById("pagerTrack"),
    screenContent: document.getElementById("screenContent"),
    screenViewport: document.getElementById("screenViewport"),
    gameButtons: document.getElementById("gameButtons"),
    gameOverlay: document.getElementById("gameOverlay"),
    playfieldWrap: document.getElementById("playfieldWrap"),
    gameCanvas: document.getElementById("gameCanvas"),
    hudPauseBtn: document.getElementById("hudPauseBtn"),
    hudExitBtn: document.getElementById("hudExitBtn"),
    hudTitle: document.getElementById("hudTitle"),
    hudBest: document.getElementById("hudBest"),
    tiltReticle: document.getElementById("tiltReticle"),
    reticleLine: document.getElementById("reticleLine"),
    reticleDot: document.getElementById("reticleDot"),
    pageDots: document.getElementById("pageDots"),
    micRing: document.getElementById("micRing"),
    sleepVeil: document.getElementById("sleepVeil"),
    powerModal: document.getElementById("powerModal"),
    wasmLoading: document.getElementById("wasmLoading"),
    hwBootBtn: document.getElementById("hwBootBtn"),
    hwPwrBtn: document.getElementById("hwPwrBtn"),
    homeStateLbl: document.getElementById("homeStateLbl"),
    homeCaption: document.getElementById("homeCaption"),
    avatarCanvas: document.getElementById("avatarCanvas"),
    musicStatus: document.getElementById("musicStatus"),
    snowballArena: document.getElementById("snowballArena"),
    tiltMeter: document.getElementById("tiltMeter"),
    meterBubble: document.getElementById("meterBubble"),
    tiltReadout: document.getElementById("tiltReadout"),
    modeNote: document.getElementById("modeNote"),
    soundToggleBtn: document.getElementById("soundToggleBtn"),
    settingsSoundBtn: document.getElementById("settingsSoundBtn"),
    brightnessSlider: document.getElementById("brightnessSlider"),
    brightnessVal: document.getElementById("brightnessVal"),
    resetSavesBtn: document.getElementById("resetSavesBtn"),
    deviceTiltBtn: document.getElementById("deviceTiltBtn"),
    // ChowGym
    cgOpenBtn: document.getElementById("chowgymOpenBtn"),
    cgOverlay: document.getElementById("chowgymOverlay"),
    cgStateLbl: document.getElementById("cgStateLbl"),
    cgAthleteBtn: document.getElementById("cgAthleteBtn"),
    cgCountLbl: document.getElementById("cgCountLbl"),
    cgTimerLbl: document.getElementById("cgTimerLbl"),
    cgBounceBtn: document.getElementById("cgBounceBtn"),
    cgPauseBtn: document.getElementById("cgPauseBtn"),
    cgStopBtn: document.getElementById("cgStopBtn"),
  };

  const gameCtx = el.gameCanvas.getContext("2d", { willReadFrequently: false });
  const gameImgData = gameCtx.createImageData(PLAYFIELD_PX, PLAYFIELD_PX);
  const avatarCtx = el.avatarCanvas.getContext("2d");

  // ---- LocalStorage persistence (namespaces match NVS on P1) ----
  function loadNamespaceObj(ns) {
    try {
      const raw = localStorage.getItem(ns);
      if (!raw) return {};
      const parsed = JSON.parse(raw);
      return parsed && typeof parsed === "object" ? parsed : {};
    } catch (_) {
      return {};
    }
  }

  window.__tatGetSavesJson = () => {
    const out = {};
    for (const ns of SAVE_NAMESPACES) {
      out[ns] = loadNamespaceObj(ns);
    }
    return JSON.stringify(out);
  };

  window.__tatOnSave = (ns, key, val) => {
    const obj = loadNamespaceObj(ns);
    obj[key] = val | 0;
    try {
      localStorage.setItem(ns, JSON.stringify(obj));
    } catch (e) {
      console.warn("localStorage save failed:", e);
    }
    if (activeGameIdx >= 0 && key === "best") {
      el.hudBest.textContent = `BEST ${val | 0}`;
    }
  };

  // ---- Minimal WebAudio tone synth for api_tone() ----
  function ensureAudio() {
    if (!soundEnabled) return null;
    if (!audioCtx && (window.AudioContext || window.webkitAudioContext)) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      audioCtx = new Ctx();
    }
    if (audioCtx && audioCtx.state === "suspended") {
      audioCtx.resume().catch(() => {});
    }
    return audioCtx;
  }

  window.__tatOnTone = (f0, f1, ms, wave, vol, delayMs) => {
    if (!soundEnabled) return;
    const ctx = ensureAudio();
    if (!ctx) return;
    const dur = Math.max(0.015, (ms || 40) / 1000);
    const start = ctx.currentTime + Math.max(0, (delayMs || 0) / 1000);
    const gain = ctx.createGain();
    const peak = Math.min(0.18, Math.max(0.01, (vol || 0.5) * 0.16));
    gain.gain.setValueAtTime(peak, start);
    gain.gain.exponentialRampToValueAtTime(0.0005, start + dur);
    gain.connect(ctx.destination);

    if (wave === 2 /* TAT_NOISE */) {
      const len = Math.max(1, Math.floor(ctx.sampleRate * dur));
      const buf = ctx.createBuffer(1, len, ctx.sampleRate);
      const data = buf.getChannelData(0);
      for (let i = 0; i < len; i++) data[i] = Math.random() * 2 - 1;
      const src = ctx.createBufferSource();
      src.buffer = buf;
      src.connect(gain);
      src.start(start);
      src.stop(start + dur);
    } else {
      const osc = ctx.createOscillator();
      osc.type = wave === 0 /* TAT_SQUARE */ ? "square" : "triangle";
      osc.frequency.setValueAtTime(Math.max(40, f0 || 440), start);
      if (f1 && f1 > 20) {
        osc.frequency.exponentialRampToValueAtTime(f1, start + dur);
      }
      osc.connect(gain);
      osc.start(start);
      osc.stop(start + dur);
    }
  };

  function setSoundEnabled(on) {
    soundEnabled = !!on;
    el.soundToggleBtn.textContent = `Sound: ${soundEnabled ? "ON" : "OFF"}`;
    el.settingsSoundBtn.textContent = soundEnabled ? "ON" : "OFF";
    el.settingsSoundBtn.classList.toggle("off", !soundEnabled);
    if (soundEnabled) ensureAudio();
  }

  // ---- Navigation (4 pages, exact P1 order) ----
  function setPage(idx) {
    currentPage = Math.max(0, Math.min(3, idx));
    el.pagerTrack.style.transform = `translateX(${-currentPage * PANEL_W}px)`;
    el.pageDots.querySelectorAll(".dot").forEach((d) => {
      d.classList.toggle("active", Number(d.dataset.page) === currentPage);
    });
    document.querySelectorAll(".quick-nav button").forEach((b) => {
      b.classList.toggle("active", Number(b.dataset.jump) === currentPage);
    });
  }

  el.pageDots.addEventListener("click", (e) => {
    const btn = e.target.closest(".dot");
    if (btn && activeGameIdx < 0) setPage(Number(btn.dataset.page));
  });

  document.querySelectorAll(".quick-nav button").forEach((btn) => {
    btn.addEventListener("click", () => {
      if (activeGameIdx >= 0) closeGame();
      wakeScreen();
      setPage(Number(btn.dataset.jump));
    });
  });

  // Swipe between shell pages when outside an active game
  el.screenViewport.addEventListener("pointerdown", (e) => {
    ensureAudio();
    if (sleeping) return;
    if (activeGameIdx >= 0) return;
    if (e.target.closest("button, input, .snowball-arena, .chowgym-overlay, .power-modal")) return;
    pagerDrag.active = true;
    pagerDrag.startX = e.clientX;
    pagerDrag.dx = 0;
    el.pagerTrack.classList.add("dragging");
    el.screenViewport.setPointerCapture(e.pointerId);
  });

  el.screenViewport.addEventListener("pointermove", (e) => {
    if (!pagerDrag.active) return;
    pagerDrag.dx = e.clientX - pagerDrag.startX;
    const base = -currentPage * PANEL_W;
    const clamped = Math.max(-3 * PANEL_W - 36, Math.min(36, base + pagerDrag.dx));
    el.pagerTrack.style.transform = `translateX(${clamped}px)`;
  });

  function finishPagerDrag() {
    if (!pagerDrag.active) return;
    pagerDrag.active = false;
    el.pagerTrack.classList.remove("dragging");
    if (pagerDrag.dx < -55 && currentPage < 3) setPage(currentPage + 1);
    else if (pagerDrag.dx > 55 && currentPage > 0) setPage(currentPage - 1);
    else setPage(currentPage);
  }
  el.screenViewport.addEventListener("pointerup", finishPagerDrag);
  el.screenViewport.addEventListener("pointercancel", finishPagerDrag);

  // ---- Tilt helpers ----
  function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }

  function setTargetTilt(ax, ay) {
    ax = clamp(ax, -1, 1);
    ay = clamp(ay, -1, 1);
    const r2 = ax * ax + ay * ay;
    if (r2 > 1) {
      const inv = 1 / Math.sqrt(r2);
      ax *= inv;
      ay *= inv;
    }
    const az = Math.sqrt(Math.max(0, 1 - ax * ax - ay * ay));
    targetTilt = { ax, ay, az };
  }

  function updateReticle(show, ox, oy, cx, cy) {
    if (!show) {
      el.tiltReticle.classList.add("hidden");
      return;
    }
    const dx = cx - ox;
    const dy = cy - oy;
    const len = Math.hypot(dx, dy);
    const ang = Math.atan2(dy, dx) * (180 / Math.PI);
    el.tiltReticle.classList.remove("hidden");
    el.reticleLine.style.left = `${ox}px`;
    el.reticleLine.style.top = `${oy}px`;
    el.reticleLine.style.width = `${len}px`;
    el.reticleLine.style.transform = `rotate(${ang}deg)`;
    el.reticleDot.style.left = `${cx}px`;
    el.reticleDot.style.top = `${cy}px`;
  }

  function getPlayfieldCoords(clientX, clientY) {
    const r = el.playfieldWrap.getBoundingClientRect();
    const sx = PLAYFIELD_PX / r.width;
    const sy = PLAYFIELD_PX / r.height;
    return {
      x: (clientX - r.left) * sx,
      y: (clientY - r.top) * sy,
    };
  }

  // Playfield pointer handling (Drag-to-tilt + Cursor tilt + Tap-to-start/menu)
  el.playfieldWrap.addEventListener("pointerdown", (e) => {
    ensureAudio();
    if (activeGameIdx < 0 || !wasmReady) return;
    const pt = getPlayfieldCoords(e.clientX, e.clientY);
    dragActive = true;
    dragOrigin = { x: pt.x, y: pt.y };
    dragDownMs = performance.now();
    dragMovedMax = 0;
    el.playfieldWrap.setPointerCapture(e.pointerId);
    Module._tat_web_touch(1, Math.round(pt.x), Math.round(PLAYFIELD_Y + pt.y), dragDownMs);
  });

  el.playfieldWrap.addEventListener("pointermove", (e) => {
    if (activeGameIdx < 0 || !wasmReady) return;
    const pt = getPlayfieldCoords(e.clientX, e.clientY);
    if (dragActive) {
      const dx = pt.x - dragOrigin.x;
      const dy = pt.y - dragOrigin.y;
      const dist = Math.hypot(dx, dy);
      if (dist > dragMovedMax) dragMovedMax = dist;
      if (tiltMode === "drag" && dist >= 6) {
        setTargetTilt(dx / DRAG_FULL_PX, dy / DRAG_FULL_PX);
        updateReticle(true, dragOrigin.x, dragOrigin.y, pt.x, pt.y);
      }
      Module._tat_web_touch(1, Math.round(pt.x), Math.round(PLAYFIELD_Y + pt.y), performance.now());
    } else if (tiltMode === "cursor") {
      const dx = pt.x - PLAYFIELD_PX / 2;
      const dy = pt.y - PLAYFIELD_PX / 2;
      const dist = Math.hypot(dx, dy);
      if (dist < CURSOR_DEADZONE_PX) setTargetTilt(0, 0);
      else setTargetTilt(dx / (PLAYFIELD_PX / 2 - 20), dy / (PLAYFIELD_PX / 2 - 20));
    }
  });

  function endPlayfieldPointer(e) {
    if (!dragActive) return;
    dragActive = false;
    const pt = getPlayfieldCoords(e.clientX, e.clientY);
    const dtMs = performance.now() - dragDownMs;
    const isTap = dragMovedMax < TAP_MOVE_PX && dtMs < TAP_MAX_MS;
    if (isTap) {
      // Guarantee flat neutral capture when Marble Maze transitions READY -> PLAYING
      setTargetTilt(0, 0);
      liveTilt = { ax: 0, ay: 0, az: 1 };
      forceFlatFrames = 3;
    } else if (tiltMode === "drag") {
      setTargetTilt(0, 0);
    }
    updateReticle(false);
    if (wasmReady && activeGameIdx >= 0) {
      Module._tat_web_touch(0, Math.round(pt.x), Math.round(PLAYFIELD_Y + pt.y), performance.now());
    }
  }
  el.playfieldWrap.addEventListener("pointerup", endPlayfieldPointer);
  el.playfieldWrap.addEventListener("pointercancel", endPlayfieldPointer);
  el.playfieldWrap.addEventListener("pointerleave", () => {
    if (tiltMode === "cursor" && !dragActive) setTargetTilt(0, 0);
  });

  // Snowball arena drag-to-tilt
  let arenaDrag = false;
  let arenaOrigin = { x: 0, y: 0 };
  el.snowballArena.addEventListener("pointerdown", (e) => {
    arenaDrag = true;
    arenaOrigin = { x: e.clientX, y: e.clientY };
    el.snowballArena.setPointerCapture(e.pointerId);
  });
  el.snowballArena.addEventListener("pointermove", (e) => {
    if (!arenaDrag) return;
    setTargetTilt((e.clientX - arenaOrigin.x) / 90, (e.clientY - arenaOrigin.y) / 90);
  });
  function stopArenaDrag() {
    if (!arenaDrag) return;
    arenaDrag = false;
    if (tiltMode === "drag") setTargetTilt(0, 0);
  }
  el.snowballArena.addEventListener("pointerup", stopArenaDrag);
  el.snowballArena.addEventListener("pointercancel", stopArenaDrag);

  // Companion bubble-level tilt meter drag
  el.tiltMeter.addEventListener("pointerdown", (e) => {
    meterDragActive = true;
    const r = el.tiltMeter.getBoundingClientRect();
    meterOrigin = { x: r.left + r.width / 2, y: r.top + r.height / 2 };
    setTargetTilt((e.clientX - meterOrigin.x) / 48, (e.clientY - meterOrigin.y) / 48);
    el.tiltMeter.setPointerCapture(e.pointerId);
  });
  el.tiltMeter.addEventListener("pointermove", (e) => {
    if (!meterDragActive) return;
    setTargetTilt((e.clientX - meterOrigin.x) / 48, (e.clientY - meterOrigin.y) / 48);
  });
  function stopMeterDrag() {
    if (!meterDragActive) return;
    meterDragActive = false;
    setTargetTilt(0, 0);
  }
  el.tiltMeter.addEventListener("pointerup", stopMeterDrag);
  el.tiltMeter.addEventListener("pointercancel", stopMeterDrag);

  // Tilt mode buttons
  function onDeviceOrient(e) {
    if (tiltMode !== "device" || e.gamma == null || e.beta == null) return;
    setTargetTilt(clamp(e.gamma / 40, -1, 1), clamp(e.beta / 40, -1, 1));
  }

  document.querySelectorAll(".mode-btn").forEach((btn) => {
    btn.addEventListener("click", async () => {
      const m = btn.dataset.mode;
      if (m === "device") {
        if (typeof DeviceOrientationEvent === "undefined") {
          el.modeNote.textContent = "DeviceOrientation unavailable here; using drag-to-tilt.";
          return;
        }
        if (typeof DeviceOrientationEvent.requestPermission === "function") {
          try {
            const res = await DeviceOrientationEvent.requestPermission();
            if (res !== "granted") {
              el.modeNote.textContent = "Motion permission denied (HTTPS required on iOS); drag-to-tilt active.";
              return;
            }
          } catch (_) {
            el.modeNote.textContent = "HTTPS required for iOS motion tilt; drag-to-tilt still works.";
            return;
          }
        }
        window.addEventListener("deviceorientation", onDeviceOrient);
        el.modeNote.textContent = "Device tilt active (HTTP on iOS may stay 0; drag still works).";
      } else if (m === "cursor") {
        el.modeNote.textContent = "Move cursor over playfield to tilt. Center = flat dead zone.";
      } else {
        el.modeNote.textContent = "Press & drag on screen or pad. Release springs flat.";
      }
      tiltMode = m;
      document.querySelectorAll(".mode-btn").forEach((b) => b.classList.toggle("active", b === btn));
      setTargetTilt(0, 0);
    });
  });

  // Keyboard: Arrows/WASD tilt (or page nav outside games), Space pause, Esc exit
  window.addEventListener("keydown", (e) => {
    if (["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "Space"].includes(e.code)) {
      e.preventDefault();
    }
    if (activeGameIdx >= 0 && wasmReady) {
      if (e.code === "Space" && !e.repeat) {
        Module._tat_web_menu_toggle();
        return;
      }
      if (e.code === "Escape" && !e.repeat) {
        closeGame();
        return;
      }
    } else if (!e.repeat) {
      if (e.code === "ArrowLeft") setPage(currentPage - 1);
      if (e.code === "ArrowRight") setPage(currentPage + 1);
    }
    keySet.add(e.code);
  });

  window.addEventListener("keyup", (e) => {
    keySet.delete(e.code);
  });

  window.addEventListener("blur", () => {
    keySet.clear();
    dragActive = false;
    meterDragActive = false;
    setTargetTilt(0, 0);
    updateReticle(false);
  });

  function applyKeyboardTilt() {
    let kx = 0, ky = 0;
    if (keySet.has("ArrowLeft") || keySet.has("KeyA")) kx -= 1;
    if (keySet.has("ArrowRight") || keySet.has("KeyD")) kx += 1;
    if (keySet.has("ArrowUp") || keySet.has("KeyW")) ky -= 1;
    if (keySet.has("ArrowDown") || keySet.has("KeyS")) ky += 1;
    if (kx !== 0 || ky !== 0) {
      setTargetTilt(kx * 0.65, ky * 0.65);
      return true;
    }
    return false;
  }

  // ---- Hardware buttons (BOOT / PWR) ----
  function wakeScreen() {
    sleeping = false;
    el.sleepVeil.classList.add("hidden");
  }
  el.sleepVeil.addEventListener("click", wakeScreen);

  function setPtt(on) {
    pttActive = on;
    el.micRing.classList.toggle("hidden", !on);
    if (on) {
      el.homeStateLbl.textContent = "Listening… (simulated)";
      el.homeCaption.textContent = "Hold BOOT to talk — simulated PTT, no audio sent";
    } else {
      el.homeStateLbl.textContent = "Ready";
      el.homeCaption.textContent = "Swipe left for Settings · right for ChowGym & Games";
    }
  }

  el.hwBootBtn.addEventListener("pointerdown", () => {
    ensureAudio();
    wakeScreen();
    el.hwBootBtn.classList.add("pressed");
    bootDidHold = false;
    if (activeGameIdx >= 0) {
      closeGame();
      return;
    }
    bootHoldTimer = setTimeout(() => {
      bootDidHold = true;
      setPtt(true);
    }, 120);
  });

  function releaseBoot() {
    el.hwBootBtn.classList.remove("pressed");
    clearTimeout(bootHoldTimer);
    if (bootDidHold) setPtt(false);
    bootDidHold = false;
  }
  el.hwBootBtn.addEventListener("pointerup", releaseBoot);
  el.hwBootBtn.addEventListener("pointercancel", releaseBoot);
  el.hwBootBtn.addEventListener("pointerleave", () => {
    if (pttActive) releaseBoot();
  });

  el.hwPwrBtn.addEventListener("pointerdown", () => {
    ensureAudio();
    el.hwPwrBtn.classList.add("pressed");
    pwrDidHold = false;
    pwrHoldTimer = setTimeout(() => {
      pwrDidHold = true;
      if (activeGameIdx >= 0) return;
      wakeScreen();
      el.powerModal.classList.remove("hidden");
    }, 550);
  });

  function releasePwr() {
    el.hwPwrBtn.classList.remove("pressed");
    clearTimeout(pwrHoldTimer);
    if (!pwrDidHold) {
      if (activeGameIdx >= 0 && wasmReady) {
        Module._tat_web_pwr_click();
      } else if (!el.powerModal.classList.contains("hidden")) {
        el.powerModal.classList.add("hidden");
      } else {
        sleeping = !sleeping;
        el.sleepVeil.classList.toggle("hidden", !sleeping);
      }
    }
    pwrDidHold = false;
  }
  el.hwPwrBtn.addEventListener("pointerup", releasePwr);
  el.hwPwrBtn.addEventListener("pointercancel", releasePwr);

  document.getElementById("pwrOptCancel").addEventListener("click", () => {
    el.powerModal.classList.add("hidden");
  });
  document.getElementById("pwrOptOff").addEventListener("click", () => {
    el.powerModal.classList.add("hidden");
    sleeping = true;
    el.sleepVeil.classList.remove("hidden");
  });
  document.getElementById("pwrOptRestart").addEventListener("click", () => {
    el.powerModal.classList.add("hidden");
    setPage(2);
    el.homeStateLbl.textContent = "Waking up… (sim)";
    setTimeout(() => {
      if (!pttActive) el.homeStateLbl.textContent = "Ready";
    }, 650);
  });

  // ---- Music Assistant (simulated) ----
  document.querySelectorAll("[data-music]").forEach((btn) => {
    btn.addEventListener("click", () => {
      el.musicStatus.textContent = `Music: ${btn.dataset.music} (simulated)`;
    });
  });

  // ---- ChowGym (simulated) ----
  let cgRunning = false;
  let cgPaused = false;
  let cgCount = 0;
  let cgElapsed = 0;
  let cgAthleteIdx = 0;
  const cgAthletes = ["Dave (sim)", "Guest (sim)"];

  function updateCgUi() {
    el.cgCountLbl.textContent = String(cgCount);
    const s = Math.floor(cgElapsed);
    el.cgTimerLbl.textContent = `${String(Math.floor(s / 60)).padStart(2, "0")}:${String(s % 60).padStart(2, "0")}`;
    el.cgStateLbl.textContent = cgPaused ? "PAUSED · SIM" : "COUNTING · SIM";
    el.cgPauseBtn.textContent = cgPaused ? "Resume" : "Pause";
    el.cgAthleteBtn.textContent = cgAthletes[cgAthleteIdx];
  }

  el.cgOpenBtn.addEventListener("click", () => {
    cgRunning = true;
    cgPaused = false;
    cgCount = 0;
    cgElapsed = 0;
    el.cgOverlay.classList.remove("hidden");
    updateCgUi();
  });
  el.cgAthleteBtn.addEventListener("click", () => {
    cgAthleteIdx = (cgAthleteIdx + 1) % cgAthletes.length;
    updateCgUi();
  });
  el.cgBounceBtn.addEventListener("click", () => {
    if (!cgPaused) {
      cgCount += 1;
      updateCgUi();
    }
  });
  el.cgPauseBtn.addEventListener("click", () => {
    cgPaused = !cgPaused;
    updateCgUi();
  });
  el.cgStopBtn.addEventListener("click", () => {
    cgRunning = false;
    cgPaused = false;
    el.cgOverlay.classList.add("hidden");
  });

  // ---- Settings & dock utilities ----
  el.soundToggleBtn.addEventListener("click", () => setSoundEnabled(!soundEnabled));
  el.settingsSoundBtn.addEventListener("click", () => setSoundEnabled(!soundEnabled));
  el.brightnessSlider.addEventListener("input", () => {
    const v = Number(el.brightnessSlider.value);
    el.brightnessVal.textContent = `${v}%`;
    el.screenContent.style.filter = `brightness(${v / 100})`;
  });
  el.resetSavesBtn.addEventListener("click", () => {
    for (const ns of SAVE_NAMESPACES) localStorage.removeItem(ns);
    if (wasmReady) {
      Module.ccall("tat_web_preload_save", null, ["string", "string", "number"], ["tat_maze", "best", 1]);
      Module.ccall("tat_web_preload_save", null, ["string", "string", "number"], ["tat_pindrop", "best", 1]);
    }
    el.hudBest.textContent = "BEST 1";
    el.modeNote.textContent = "Saved BEST values reset to 1.";
  });

  // ---- Snowball physics (shell recreation matching muse_ui.c) ----
  const SB_COLS = [
    "#ffffff", "#dfefff", "#ffffff", "#c1272d", "#ffffff",
    "#2e7d46", "#ffffff", "#dfefff", "#ffffff", "#f4aaa0",
  ];
  const snowballs = SB_COLS.map((color, i) => {
    const r = 12 + (i % 4) * 5;
    const node = document.createElement("div");
    node.className = "snowball";
    node.style.width = `${r * 2}px`;
    node.style.height = `${r * 2}px`;
    node.style.background = color;
    el.snowballArena.appendChild(node);
    return {
      node,
      r,
      x: 40 + ((i * 31) % 280),
      y: 26 + ((i * 37) % 130),
      vx: 0,
      vy: 0,
    };
  });

  function stepSnowballs() {
    const W = 368;
    const H = 204;
    const gx = clamp(liveTilt.ax * 0.55, -1, 1);
    const gy = clamp(liveTilt.ay * 0.55, -1, 1);
    for (let i = 0; i < snowballs.length; i++) {
      const b = snowballs[i];
      b.vx = (b.vx + gx) * 0.985;
      b.vy = (b.vy + gy + 0.12) * 0.985;
      b.x += b.vx;
      b.y += b.vy;
      if (b.x < b.r) { b.x = b.r; b.vx = -b.vx * 0.72; }
      if (b.x > W - b.r) { b.x = W - b.r; b.vx = -b.vx * 0.72; }
      if (b.y < b.r) { b.y = b.r; b.vy = -b.vy * 0.72; }
      if (b.y > H - b.r) { b.y = H - b.r; b.vy = -b.vy * 0.72; b.vx *= 0.96; }
      for (let k = i + 1; k < snowballs.length; k++) {
        const c = snowballs[k];
        const dx = c.x - b.x;
        const dy = c.y - b.y;
        const rr = b.r + c.r;
        const d2 = dx * dx + dy * dy;
        if (d2 > 0.01 && d2 < rr * rr) {
          const d = Math.sqrt(d2);
          const push = ((rr - d) / d) * 0.5;
          b.x -= dx * push; b.y -= dy * push;
          c.x += dx * push; c.y += dy * push;
          const tvx = b.vx; b.vx = c.vx * 0.9; c.vx = tvx * 0.9;
          const tvy = b.vy; b.vy = c.vy * 0.9; c.vy = tvy * 0.9;
        }
      }
      b.node.style.transform = `translate(${(b.x - b.r).toFixed(1)}px, ${(b.y - b.r).toFixed(1)}px)`;
    }
  }

  // ---- Pixel Muse Avatar (simulated, crisp pixel grid) ----
  function drawAvatar(tSec) {
    const ctx = avatarCtx;
    const S = 16; // 16x16 grid scaled to 160x160
    const P = 10;
    ctx.clearRect(0, 0, 160, 160);
    const bobY = Math.round(Math.sin(tSec * 2.6) * 0.45);
    const blink = (tSec % 4.2) > 4.02;
    const px = (x, y, w, h, col) => {
      ctx.fillStyle = col;
      ctx.fillRect(x * P, (y + bobY) * P, w * P, h * P);
    };
    const bodyCol = pttActive ? "#e16a6a" : "#a77dff";
    const hiCol = pttActive ? "#ffaaaa" : "#d8c4ff";
    const darkCol = "#1a142b";
    // Outer glow ears / antennas
    px(4, 2, 2, 2, bodyCol);
    px(10, 2, 2, 2, bodyCol);
    // Head body
    px(3, 4, 10, 8, bodyCol);
    px(2, 5, 12, 6, bodyCol);
    px(4, 4, 6, 1, hiCol);
    // Face plate
    px(4, 6, 8, 5, darkCol);
    // Eyes
    if (blink) {
      px(5, 8, 2, 1, "#ffffff");
      px(9, 8, 2, 1, "#ffffff");
    } else if (pttActive) {
      px(5, 7, 2, 2, "#fff0f0");
      px(9, 7, 2, 2, "#fff0f0");
    } else {
      px(5, 7, 2, 2, "#8ecae6");
      px(9, 7, 2, 2, "#8ecae6");
      px(5, 7, 1, 1, "#ffffff");
      px(9, 7, 1, 1, "#ffffff");
    }
    // Smile / speaking mouth
    if (pttActive && Math.floor(tSec * 8) % 2 === 0) {
      px(7, 9, 2, 2, "#ffd166");
    } else {
      px(6, 10, 4, 1, "#f2efff");
    }
    // Feet
    px(4, 12, 3, 2, bodyCol);
    px(9, 12, 3, 2, bodyCol);
    // Sparkles
    if (Math.floor(tSec * 2) % 2 === 0) px(1, 3, 1, 1, hiCol);
    else px(14, 3, 1, 1, hiCol);
    void S;
  }

  // ---- WASM Game Launch / Close ----
  function renderGameButtons() {
    el.gameButtons.innerHTML = "";
    for (const g of gamesList) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "game-btn";
      btn.textContent = g.name;
      btn.style.borderColor = g.accent;
      btn.style.background = g.bg;
      btn.style.color = g.accent;
      btn.addEventListener("click", () => openGame(g.idx));
      el.gameButtons.appendChild(btn);
    }
  }

  function openGame(idx) {
    if (!wasmReady) return;
    ensureAudio();
    wakeScreen();
    setTargetTilt(0, 0);
    liveTilt = { ax: 0, ay: 0, az: 1 };
    if (!Module._tat_web_start(idx)) {
      console.error("Failed to start game index", idx);
      return;
    }
    activeGameIdx = idx;
    const g = gamesList[idx];
    el.hudTitle.textContent = g.name.toUpperCase();
    el.hudTitle.style.color = g.accent;
    lastBest = Module._tat_web_best();
    el.hudBest.textContent = `BEST ${lastBest}`;
    lastMenuOpen = false;
    el.hudPauseBtn.textContent = "PAUSE";
    el.gameOverlay.classList.remove("hidden");
    el.pageDots.classList.add("hidden");
    blitFramebuffer();
  }

  function closeGame() {
    if (activeGameIdx < 0) return;
    if (wasmReady) Module._tat_web_stop();
    activeGameIdx = -1;
    dragActive = false;
    setTargetTilt(0, 0);
    updateReticle(false);
    el.gameOverlay.classList.add("hidden");
    el.pageDots.classList.remove("hidden");
    setPage(0);
  }

  el.hudPauseBtn.addEventListener("click", () => {
    if (wasmReady && activeGameIdx >= 0) Module._tat_web_menu_toggle();
  });
  el.hudExitBtn.addEventListener("click", closeGame);

  function blitFramebuffer() {
    const ptr = Module._tat_web_fb_ptr();
    const size = Module._tat_web_fb_size();
    const slice = Module.HEAPU8.subarray(ptr, ptr + size);
    gameImgData.data.set(slice);
    gameCtx.putImageData(gameImgData, 0, 0);
  }

  // ---- Main 60fps loop ----
  let lastTs = performance.now();
  function frame(ts) {
    const dt = clamp((ts - lastTs) / 1000, 0.001, 0.05);
    lastTs = ts;

    // Keyboard fallback overrides release spring when held
    const kbHeld = applyKeyboardTilt();
    if (!kbHeld && !dragActive && !meterDragActive && !arenaDrag && tiltMode === "drag") {
      // Smooth spring back to flat
      targetTilt.ax *= 0.72;
      targetTilt.ay *= 0.72;
      if (Math.abs(targetTilt.ax) < 0.005) targetTilt.ax = 0;
      if (Math.abs(targetTilt.ay) < 0.005) targetTilt.ay = 0;
      targetTilt.az = Math.sqrt(Math.max(0, 1 - targetTilt.ax * targetTilt.ax - targetTilt.ay * targetTilt.ay));
    }

    if (forceFlatFrames > 0) {
      liveTilt = { ax: 0, ay: 0, az: 1 };
      forceFlatFrames -= 1;
    } else {
      liveTilt.ax += (targetTilt.ax - liveTilt.ax) * 0.45;
      liveTilt.ay += (targetTilt.ay - liveTilt.ay) * 0.45;
      liveTilt.az = Math.sqrt(Math.max(0, 1 - liveTilt.ax * liveTilt.ax - liveTilt.ay * liveTilt.ay));
    }

    // Companion bubble-level readout
    el.meterBubble.style.transform = `translate(${(liveTilt.ax * 44).toFixed(1)}px, ${(liveTilt.ay * 44).toFixed(1)}px)`;
    el.tiltReadout.textContent = `${liveTilt.ax.toFixed(2)}, ${liveTilt.ay.toFixed(2)} g`;

    // Avatar page roll matching sp1_tick() hysteresis
    if (currentPage === 2 && activeGameIdx < 0) {
      let want = avatarRollDeg;
      if (liveTilt.ax > 0.7) want = 90;
      else if (liveTilt.ax < -0.7) want = -90;
      else if (Math.abs(liveTilt.ax) < 0.45) want = 0;
      if (want !== avatarRollDeg) {
        avatarRollDeg = want;
        el.avatarCanvas.style.transform = `rotate(${avatarRollDeg}deg)`;
      }
      avatarBlinkT += dt;
      drawAvatar(avatarBlinkT);
    }

    // Snowball physics on Games page
    if (currentPage === 0 && activeGameIdx < 0) {
      stepSnowballs();
    }

    // ChowGym timer
    if (cgRunning && !cgPaused) {
      cgElapsed += dt;
      updateCgUi();
    }

    // Active WASM game step
    if (activeGameIdx >= 0 && wasmReady) {
      Module._tat_web_set_tilt(liveTilt.ax, liveTilt.ay, liveTilt.az);
      Module._tat_web_step(dt);
      if (Module._tat_web_exit_requested()) {
        closeGame();
      } else {
        blitFramebuffer();
        const menuOpen = Module._tat_web_menu_is_open() !== 0;
        if (menuOpen !== lastMenuOpen) {
          lastMenuOpen = menuOpen;
          el.hudPauseBtn.textContent = menuOpen ? "RESUME" : "PAUSE";
        }
        const best = Module._tat_web_best();
        if (best !== lastBest) {
          lastBest = best;
          el.hudBest.textContent = `BEST ${best}`;
        }
      }
    }

    requestAnimationFrame(frame);
  }

  // ---- Read-only / test inspection handle ----
  window.__virtualP1 = {
    getState: () => ({
      wasmReady,
      currentPage,
      activeGameIdx,
      activeGameId: activeGameIdx >= 0 ? gamesList[activeGameIdx].id : null,
      tilt: { ...liveTilt },
      best: wasmReady && activeGameIdx >= 0 ? Module._tat_web_best() : null,
      menuOpen: wasmReady && activeGameIdx >= 0 ? Module._tat_web_menu_is_open() !== 0 : false,
      saves: JSON.parse(window.__tatGetSavesJson()),
      cgCount,
    }),
    setPage,
    openGame,
    closeGame,
    setTilt: (ax, ay) => {
      setTargetTilt(ax, ay);
      liveTilt = { ...targetTilt };
    },
    getModule: () => Module,
  };

  // ---- Init WASM ----
  setPage(2);
  drawAvatar(0);
  requestAnimationFrame(frame);

  CreateTatModule()
    .then((mod) => {
      Module = mod;
      Module._tat_web_init();
      const count = Module._tat_web_game_count();
      gamesList = [];
      for (let i = 0; i < count; i++) {
        const rawName = Module.UTF8ToString(Module._tat_web_game_name(i));
        // Nice title case for Games page button
        const niceName = rawName
          .toLowerCase()
          .replace(/\b\w/g, (c) => c.toUpperCase());
        gamesList.push({
          idx: i,
          id: Module.UTF8ToString(Module._tat_web_game_id(i)),
          name: niceName,
          accent: Module.UTF8ToString(Module._tat_web_game_accent(i)),
          bg: Module.UTF8ToString(Module._tat_web_game_bg(i)),
        });
      }
      renderGameButtons();
      wasmReady = true;
      el.wasmLoading.classList.add("hidden");
    })
    .catch((err) => {
      console.error("WASM init failed:", err);
      el.wasmLoading.textContent = "Failed to load WASM bundle";
    });
})();
