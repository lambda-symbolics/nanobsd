user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);

// --- power-saving knobs (added 2026-09-19) ---
// Frame rate follows the display again (-1); capped at 30 until 2026-09-27
user_pref("layout.frame_rate", -1);
user_pref("image.animation_mode", "once");
user_pref("toolkit.cosmeticAnimations.enabled", false);
// Background-tab timer throttling (fewer CPU wakeups)
user_pref("dom.min_background_timeout_value", 10000);
// Size of the shared web-content process pool.  With Fission (site
// isolation) this does NOT cap Firefox's content processes: each isolated
// site gets its own process on top (dom.ipc.processCount.webIsolated per
// site), so the count grows with the number of sites open.
user_pref("dom.ipc.processCount", 4);
// Session store to disk every 60s instead of 15s (fewer NVMe wakeups)
user_pref("browser.sessionstore.interval", 60000);
// Block autoplay video+audio (no background CPU/GPU spin)
user_pref("media.autoplay.default", 5);
// Kill periodic telemetry / background network wakeups
user_pref("toolkit.telemetry.enabled", false);
user_pref("toolkit.telemetry.unified", false);
user_pref("datareporting.healthreport.uploadEnabled", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("app.shield.optoutstudies.enabled", false);
user_pref("browser.newtabpage.activity-stream.feeds.section.topstories", false);
user_pref("browser.newtabpage.activity-stream.showSponsored", false);
user_pref("browser.newtabpage.activity-stream.showSponsoredTopSites", false);
user_pref("network.prefetch-next", false);
user_pref("network.predictor.enabled", false);

// 2026-10-02: hardware video decoding through VA-API (intel-media-driver iHD
// in /usr/local/lib/dri, kernel 133).  The NetBSD build has the RDD media
// process off by default, and VA-API only runs there.  Revert: user.js.bak-20261002.
user_pref("media.hardware-video-decoding.enabled", true);
user_pref("media.hardware-video-decoding.force-enabled", true);
user_pref("media.rdd-process.enabled", true);
user_pref("media.rdd-ffvpx.enabled", true);
user_pref("media.rdd-ffmpeg.enabled", true);

// 2026-10-06: tell pages the user prefers reduced motion.  Only pages that
// honour prefers-reduced-motion change; nothing else is forced.
// Revert: user.js.bak-20261006.
user_pref("ui.prefersReducedMotion", 1);

// 2026-12-26: screen sharing through the wlr-screencopy capturer of our
// libwebrtc. If PipeWire capture is allowed, Firefox uses the desktop portal.
// The Nano has no portal. The pkgsrc build sets
// media.navigator.permission.disabled to true. The prompt contains the picker
// for the screen, so the prompts are on. Revert: user.js.bak-20261226.
user_pref("media.webrtc.capture.allow-pipewire", false);
user_pref("media.navigator.permission.disabled", false);
