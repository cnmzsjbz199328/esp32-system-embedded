// Waveshare 1.54" 240x240 LCD Master Simulator Engine with Optimistic UI & Intent Calling

document.addEventListener('DOMContentLoaded', () => {
    const canvas = document.getElementById('lcdCanvas');
    const ctx = canvas.getContext('2d');

    const state = {
        activeApp: 'voice',
        cardIndex: 0,
        totalCards: 4,
        uptime: 0,
        cpuUsage: 34.5,
        freeRamKb: 2097,
        totalRamKb: 8192,
        battery: 88,
        // Science Sub-app
        scienceMode: 0,
        fourierTime: 0,
        pendulum: { theta1: Math.PI/2, theta2: Math.PI/2, omega1: 0, omega2: 0, trail: [] },
        // Reminder Sub-app
        reminders: [
            { id: 1, time: "14:30", title: "TEAM STANDUP", enabled: true },
            { id: 2, time: "16:00", title: "SOLAR LAB TOUR", enabled: true },
            { id: 3, time: "18:00", title: "WORKOUT ALARM", enabled: false },
            { id: 4, time: "20:30", title: "AI VOICE SYNC", enabled: true }
        ],
        selectedReminderIndex: 0,
        // Environment card — filled from GET /api/weather, never hardcoded here.
        // null means "not fetched yet", which the card renders as a syncing state.
        weather: null,
        weatherError: null,
        // Voice AI Sub-app
        voiceState: 0, // 0: IDLE, 1: LISTENING, 2: THINKING, 3: SPEAKING
        dialogs: [
            { sender: "AI", text: "你好！我是小智。可以对我说：“开启太阳系”或“查天气”！" }
        ],
        // Radio & BBC News Sub-app
        // `url` on RSS entries is a feed, not audio: the <enclosure> MP3 has to be
        // resolved before playback (see docs/PLAN_RADIO.md).
        radioPresets: [
            { id: "bbc_world_live", name: "BBC World Service", category: "LIVE NEWS 24/7", url: "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service", bitrate: "128 kbps", codec: "MP3" },
            { id: "bbc_global_podcast", name: "BBC Global News", category: "NEWS PODCAST", url: "https://podcasts.files.bbci.co.uk/p02nq0gn.rss", bitrate: "128 kbps", codec: "MP3" },
            { id: "npr_news_now", name: "NPR News Now", category: "HOURLY FLASH", url: "https://feeds.npr.org/500005/podcast.xml", bitrate: "128 kbps", codec: "MP3" },
            { id: "nhk_world_news", name: "NHK World English", category: "WORLD NEWS", url: "https://www.nhk.or.jp/rj/podcast/rss/english.xml", bitrate: "128 kbps", codec: "MP3" },
            { id: "radio_paradise", name: "Radio Paradise", category: "MUSIC MP3", url: "http://stream.radioparadise.com/mp3-128", bitrate: "128 kbps", codec: "MP3" },
            { id: "fip_france", name: "FIP Radio France", category: "MUSIC & CULTURE", url: "http://icecast.radiofrance.fr/fip-midfi.mp3", bitrate: "128 kbps", codec: "MP3" }
        ],
        activeRadioIndex: 0,
        radioView: 'now',        // 'now' | 'list'
        // Mirrors core::RadioPlaybackState. Driven by the real <audio> element,
        // not a timer — see the RADIO STATE section.
        radioState: 'stopped',   // stopped | connecting | playing | paused | error
        radioStateTime: 0,
        radioError: null,        // short text shown when radioState === 'error'
        radioEpisode: null,      // podcast episode title, when the Worker returns one
        wsConnected: false,
        ttsEnabled: true,
        thinkingAnimDots: "...",
        // Music Sub-app — mirrors apps/music/app_music.h MusicState enum.
        // States: 'idle_listening' | 'searching' | 'selecting_track' | 'playing' | 'paused'
        // All data comes from the backend (/api/music/search); nothing is hardcoded.
        musicState: 'idle_listening',
        musicListeningTimer: 10.0,   // 10-second active voice / selection window
        musicAnimTime: 0.0,
        musicPlaybackProgress: 0.0,  // 0.0 … 1.0
        musicCurrentSec: 0,
        musicDurationSec: 0,
        musicCurrentTitle: '',
        musicCurrentArtist: '',
        musicCurrentStreamUrl: '',   // proxied stream URL on our own Worker
        musicSelectedIndex: 0,
        musicResults: [],            // filled by /api/music/search — never hardcoded
        musicArtistMeta: null,       // TheAudioDB artist metadata, may be null
        musicSearchQuery: '',        // last query sent to the API
        musicSearchError: null       // non-null when the last search failed
    };

    const COLORS = {
        DARK_BG: '#080810',
        CARD_BG: '#181C28',
        CARD_BORDER: '#2A3048',
        CYBER_BLUE: '#00ffff',
        CYBER_PURPLE: '#bb00ff',
        CYBER_GREEN: '#00ff66',
        CYBER_ORANGE: '#ff8800',
        CYBER_RED: '#ff2255',
        TEXT_MUTED: '#808080',
        WHITE: '#ffffff'
    };

    // Radio station-list layout, in 240x240 design space.
    // Must stay in sync with apps/radio/app_radio.cpp.
    const RADIO_LIST_TOP = 30;
    const RADIO_ROW_H = 30;
    const RADIO_LIST_FOOTER_Y = 212;

    // Music track-list layout. Mirrors core/music_track.h — drawing and hit
    // testing both read these, because when they were separate constants they
    // drifted and the bottom third of each row selected the row above it.
    const MUSIC_LIST_TOP = 52;
    const MUSIC_ROW_H = 34;
    const MUSIC_ROW_GAP = 3;
    const MUSIC_ROW_STEP = MUSIC_ROW_H + MUSIC_ROW_GAP;
    const MUSIC_CONTROLS_Y = 200;
    const MUSIC_BTN_MIC_MAX = 80;
    const MUSIC_BTN_PLAY_MAX = 160;
    const MUSIC_LISTEN_WINDOW_S = 10.0;

    // --- 1. Cloudflare Workers AI Real WebSocket Connection ---
    const CLOUD_WS_URL = "wss://esp32-cyber-backend.tj15982183241.workers.dev";
    // Same worker over HTTP, for the REST endpoints (/api/weather, /api/tts).
    const CLOUD_HTTP_BASE = CLOUD_WS_URL.replace(/^ws/, "http").replace(/\/ws\/?$/, "");
    let ws = null;
    let wsRetryDelay = 1000; // ms — starts at 1s, doubles on each failure (max 30s)

    function initCloudWebSocket() {
        try {
            ws = new WebSocket(CLOUD_WS_URL);
            ws.onopen = () => {
                state.wsConnected = true;
                wsRetryDelay = 1000; // reset backoff on successful connection
                const statusEl = document.getElementById('cloudStatusText');
                if (statusEl) statusEl.textContent = "Cloudflare Workers AI (已连接)";
                console.log("[Simulator] Connected to Cloudflare Workers AI Live Engine!");
            };
            ws.onmessage = (event) => {
                const msg = JSON.parse(event.data);

                if (msg.type === "status" && msg.state === "THINKING") {
                    state.voiceState = 2; // THINKING
                }

                if (msg.type === "ai_response") {
                    if (msg.error) console.error("[Cloud AI Error]", msg.action, msg.error);

                    // Live readings ride along with the intent, so asking about the
                    // weather also refreshes the card behind it.
                    if (msg.weather) applyWeather(msg.weather);

                    // Dynamic Local Reminder CRUD Updates
                    if (msg.action === "ADD_REMINDER_SUCCESS" && msg.reminderItem) {
                        state.reminders.push({
                            id: Date.now(),
                            time: msg.reminderItem.time,
                            title: msg.reminderItem.title,
                            enabled: true
                        });
                    }

                    // The server may send a sentence shape instead of a sentence
                    // when the values live here (device counters, the reminder list).
                    // applyIntent finishes it — and performs the deletion it describes.
                    const spoken = msg.speechTemplate ? applyIntent(msg) : { text: msg.text, audioUrl: msg.audioUrl };

                    state.dialogs = state.dialogs.filter(d => d.text !== "正在思考指令并分析中...");
                    state.dialogs.push({ sender: "AI", text: spoken.text });
                    if (state.dialogs.length > 3) state.dialogs.shift();

                    // A launch command gets an acknowledgement blip, not a spoken
                    // line — the app switching on screen is the confirmation, and
                    // the transcript above already carries the text. Only replies
                    // that say something the screen doesn't go to SPEAKING.
                    if (spoken.audioUrl) {
                        state.voiceState = 3; // SPEAKING
                        playAudio(spoken.audioUrl, spoken.text);
                    } else {
                        state.voiceState = 0; // IDLE
                        playAckBeep();
                    }

                    // Execute Intent Action & Direct Sub-App Calling
                    if (msg.targetApp) {
                        setTimeout(() => {
                            state.activeApp = msg.targetApp;
                            if (msg.mode !== undefined) state.scienceMode = msg.mode;
                            if (msg.cardIndex !== undefined) state.cardIndex = msg.cardIndex;
                            // LAUNCH_MUSIC: open the voice window so the user can
                            // say the song title straight away. The server sets
                            // how long it stays open.
                            if (msg.targetApp === 'music') {
                                musicStop();
                                state.musicState = 'idle_listening';
                                state.musicListeningTimer =
                                    Number(msg.listeningTimeout) || MUSIC_LISTEN_WINDOW_S;
                                state.musicResults = [];
                                state.musicSearchError = null;
                            }
                            updateActiveRouterBtn();
                        }, 2200);
                    }
                }
            };
            ws.onerror = (err) => { console.warn("[Simulator WS Error]", err); };
            ws.onclose = () => {
                state.wsConnected = false;
                // Exponential backoff: 1s → 2s → 4s → 8s → 16s → 30s (max)
                console.log(`[Simulator] WS closed. Retrying in ${wsRetryDelay}ms...`);
                setTimeout(initCloudWebSocket, wsRetryDelay);
                wsRetryDelay = Math.min(wsRetryDelay * 2, 30000);
            };
        } catch (e) {
            console.warn("WebSocket init failed", e);
        }
    }
    initCloudWebSocket();

    function ttsUrlFor(text) {
        return `${CLOUD_HTTP_BASE}/api/tts?text=${encodeURIComponent(text)}`;
    }

    // Finishes a server-sent sentence shape using values only the device holds, and
    // carries out the action the sentence claims. Returns { text, audioUrl }; the
    // audio is synthesized from the *resolved* text, so what is spoken is always
    // what happened.
    function applyIntent(msg) {
        let text = msg.speechTemplate;

        if (msg.action === "SHOW_TELEMETRY") {
            text = text
                .replace("{cpu}", state.cpuUsage.toFixed(1))
                .replace("{freeRam}", String(state.freeRamKb))
                .replace("{uptime}", String(Math.floor(state.uptime)));
        } else if (msg.action === "DELETE_REMINDER") {
            const idx = findReminderIndex(msg.reminderQuery);
            if (idx < 0) {
                return { text: msg.noMatchSpeech, audioUrl: ttsUrlFor(msg.noMatchSpeech) };
            }
            const [removed] = state.reminders.splice(idx, 1);
            if (state.selectedReminderIndex >= state.reminders.length) {
                state.selectedReminderIndex = Math.max(0, state.reminders.length - 1);
            }
            text = text.replace("{target}", `${removed.time} ${removed.title}`);
        }

        return { text, audioUrl: ttsUrlFor(text) };
    }

    // Prefers an entry matching every criterion the server extracted, then falls
    // back to any single match. Returns -1 rather than guessing — deleting the wrong
    // reminder is worse than admitting the request was ambiguous.
    function findReminderIndex(query) {
        if (!query) return -1;
        const keyword = (query.keyword || "").trim().toLowerCase();
        const timeOf = r => (query.time ? r.time === query.time : null);
        const kwOf = r => (keyword ? r.title.toLowerCase().includes(keyword) : null);

        const strict = state.reminders.findIndex(r => {
            const checks = [timeOf(r), kwOf(r)].filter(c => c !== null);
            return checks.length > 0 && checks.every(Boolean);
        });
        if (strict >= 0) return strict;

        return state.reminders.findIndex(r => timeOf(r) === true || kwOf(r) === true);
    }

    // --- 1b. Live Environment Readings ---
    function applyWeather(weather) {
        state.weather = weather;
        state.weatherError = null;
    }

    async function refreshWeather() {
        try {
            const resp = await fetch(`${CLOUD_HTTP_BASE}/api/weather`);
            const body = await resp.json();
            // An old worker build answers /api/weather with its 200 root payload,
            // so a missing `success` means "endpoint not deployed", not "offline".
            if (!body.success) throw new Error(body.error || (resp.ok ? "endpoint not deployed" : `HTTP ${resp.status}`));
            applyWeather(body.weather);
        } catch (err) {
            state.weatherError = String(err.message || err);
            console.warn("[Weather] refresh failed:", err);
        }
    }
    refreshWeather();
    // Upstream readings update hourly and the worker caches for 10 minutes, so
    // polling faster than this only burns requests.
    setInterval(refreshWeather, 10 * 60 * 1000);

    // --- 2. Real Server-Side Audio Stream & Fallback Browser TTS ---
    let activeAudio = null;

    // Short two-tone blip for "command received". Synthesised locally rather than
    // fetched so a launch stays a zero-network-roundtrip path; the ESP32 build will
    // want the equivalent as a small PCM buffer pushed straight to I2S.
    let ackCtx = null;
    function playAckBeep() {
        if (!state.ttsEnabled) return;
        try {
            const Ctx = window.AudioContext || window.webkitAudioContext;
            if (!Ctx) return;
            if (!ackCtx) ackCtx = new Ctx();
            if (ackCtx.state === "suspended") ackCtx.resume();

            const now = ackCtx.currentTime;
            const osc = ackCtx.createOscillator();
            const gain = ackCtx.createGain();
            osc.type = "sine";
            osc.frequency.setValueAtTime(880, now);
            osc.frequency.setValueAtTime(1320, now + 0.06);
            // Ramp instead of a hard stop, otherwise the cut produces an audible click.
            gain.gain.setValueAtTime(0.0001, now);
            gain.gain.exponentialRampToValueAtTime(0.25, now + 0.01);
            gain.gain.exponentialRampToValueAtTime(0.0001, now + 0.14);
            osc.connect(gain).connect(ackCtx.destination);
            osc.start(now);
            osc.stop(now + 0.15);
        } catch (err) {
            console.warn("[Audio] ack beep failed:", err);
        }
    }
    function playAudio(audioUrl, fallbackText) {
        if (!state.ttsEnabled) return;
        
        if (activeAudio) {
            try { activeAudio.pause(); } catch(e){}
            activeAudio = null;
        }
        if ('speechSynthesis' in window) {
            window.speechSynthesis.cancel();
        }

        if (audioUrl) {
            let fullUrl = audioUrl;
            if (!audioUrl.startsWith("http")) {
                const baseHost = CLOUD_WS_URL.replace(/^ws/, "http").replace(/\/ws\/?$/, "");
                fullUrl = baseHost + audioUrl;
            }
            console.log("[Audio Player] Playing server audio:", fullUrl);
            const audio = new Audio(fullUrl);
            activeAudio = audio;
            audio.play().catch(err => {
                console.warn("[Audio Player] Remote MP3 audio play failed, falling back to browser TTS:", err);
                speakText(fallbackText);
            });
        } else {
            speakText(fallbackText);
        }
    }

    function speakText(text) {
        if (!state.ttsEnabled || !('speechSynthesis' in window)) return;
        window.speechSynthesis.cancel();
        const utterance = new SpeechSynthesisUtterance(text);
        utterance.lang = 'zh-CN';
        utterance.rate = 1.0;
        utterance.pitch = 1.1;
        window.speechSynthesis.speak(utterance);
    }

    // --- 3. Optimistic Voice Prompt Trigger Handler ---
    function triggerOptimisticVoicePrompt(userText) {
        // 1. Instant Optimistic UI Update (0ms delay)
        state.voiceState = 2; // THINKING
        state.dialogs.push({ sender: "USER", text: userText });
        state.dialogs.push({ sender: "AI", text: "正在思考指令并分析中..." });
        if (state.dialogs.length > 4) state.dialogs.shift();

        // 2. Send to Cloudflare Workers AI
        if (ws && state.wsConnected) {
            ws.send(JSON.stringify({ type: "chat", text: userText }));
        } else {
            // Local Fallback Match
            setTimeout(() => {
                state.dialogs = state.dialogs.filter(d => d.text !== "正在思考指令并分析中...");
                state.dialogs.push({ sender: "AI", text: `[离线回复]: 收到“${userText}”` });
                state.voiceState = 3;
            }, 800);
        }
    }

    // --- 4. Real Browser Microphone Speech Recognition ---
    const SpeechRecognition = window.SpeechRecognition || window.webkitSpeechRecognition;
    let recognition = null;

    if (SpeechRecognition) {
        recognition = new SpeechRecognition();
        recognition.lang = 'zh-CN';
        recognition.continuous = false;
        recognition.interimResults = false;

        recognition.onstart = () => {
            state.voiceState = 1; // LISTENING
        };

        recognition.onresult = (event) => {
            const transcript = event.results[0][0].transcript;
            console.log("[Mic Recognized]:", transcript);

            // When the Music app is actively listening, the mic input is a
            // search query — route it to the backend search API instead of the
            // general voice assistant.
            if (state.activeApp === 'music' && state.musicState === 'idle_listening') {
                musicSearch(transcript);
            } else {
                triggerOptimisticVoicePrompt(transcript);
            }
        };

        recognition.onerror = (event) => {
            console.warn("[Mic Error]", event.error);
            state.voiceState = 0;
        };

        recognition.onend = () => {
            if (state.voiceState === 1) state.voiceState = 0;
        };
    }

    // --- Animation Loop ---
    let lastTime = performance.now();

    function loop(now) {
        const dt = (now - lastTime) / 1000;
        lastTime = now;

        state.uptime += dt;
        state.fourierTime += dt * 2.0;

        // Animated dots for Optimistic Thinking state
        if (Math.floor(state.uptime * 3) % 3 === 0) state.thinkingAnimDots = ".";
        else if (Math.floor(state.uptime * 3) % 3 === 1) state.thinkingAnimDots = "..";
        else state.thinkingAnimDots = "...";

        state.cpuUsage = 25.0 + 18.0 * Math.sin(state.uptime * 1.5) + 10.0 * Math.cos(state.uptime * 3.2);
        state.cpuUsage = Math.max(5.0, Math.min(98.0, state.cpuUsage));

        updateRadioState(dt);
        updateMusicState(dt);

        renderScreen();
        requestAnimationFrame(loop);
    }

    function renderScreen() {
        ctx.clearRect(0, 0, 240, 240);
        switch (state.activeApp) {
            case 'dashboard': renderDashboardApp(); break;
            case 'science': renderScienceApp(); break;
            case 'reminder': renderReminderApp(); break;
            case 'voice': renderVoiceApp(); break;
            case 'radio': renderRadioApp(); break;
            case 'music': renderMusicApp(); break;
        }
    }

    // --- SHARED WEB AUDIO GRAPH ---
    //
    // One AudioContext for the whole session, shared by radio and music.
    // createMediaElementSource can only ever be called once per element, so each
    // element gets its analyser attached exactly once at startup and station or
    // track changes reassign .src rather than rebuilding the graph.

    let audioCtx = null;

    function ensureAudioContext() {
        if (audioCtx) return audioCtx;
        try {
            audioCtx = new (window.AudioContext || window.webkitAudioContext)();
        } catch (err) {
            console.warn('[audio] Web Audio unavailable, spectra will stay flat:', err);
            audioCtx = null;
        }
        return audioCtx;
    }

    // Autoplay policy: the context starts suspended until a user gesture, and
    // every path into playback is behind a click.
    function resumeAudioContext() {
        if (audioCtx && audioCtx.state === 'suspended') audioCtx.resume();
    }

    function attachAnalyser(element) {
        const actx = ensureAudioContext();
        if (!actx) return null;
        try {
            const source = actx.createMediaElementSource(element);
            const node = actx.createAnalyser();
            node.fftSize = 256;
            node.smoothingTimeConstant = 0.75;
            source.connect(node);
            node.connect(actx.destination);
            return node;
        } catch (err) {
            console.warn('[audio] analyser attach failed:', err);
            return null;
        }
    }

    // Eight log-spaced bands over the FFT bins, matching the MIN_HZ/MAX_HZ range
    // in audio/spectrum_analyzer.h so the firmware and the simulator show the
    // same shape. `out` is written in place; nothing is allocated per frame.
    function sampleBands(node, bins, out, audible) {
        if (!node || !audible) {
            for (let i = 0; i < out.length; i++) out[i] *= 0.88; // decay
            return;
        }
        node.getByteFrequencyData(bins);

        const nyquist = audioCtx.sampleRate / 2;
        const hzPerBin = nyquist / bins.length;
        const MIN_HZ = 60, MAX_HZ = 10000;
        const ratio = MAX_HZ / MIN_HZ;

        for (let b = 0; b < out.length; b++) {
            const lo = MIN_HZ * Math.pow(ratio, b / out.length);
            const hi = MIN_HZ * Math.pow(ratio, (b + 1) / out.length);
            let first = Math.max(0, Math.floor(lo / hzPerBin));
            let last = Math.min(bins.length - 1, Math.ceil(hi / hzPerBin));
            if (last < first) last = first;

            let sum = 0;
            for (let i = first; i <= last; i++) sum += bins[i];
            const avg = sum / (last - first + 1) / 255;

            // The analyser already smooths; this just keeps bars from twitching.
            out[b] += (avg - out[b]) * 0.45;
        }
    }

    // --- MUSIC STATE (mirrors apps/music/app_music.cpp MusicApp::onUpdate) ---
    //
    // Real data flow:
    //   1. User says song title/artist while in idle_listening
    //   2. musicSearch(query) -> GET /api/music/search?q= -> state -> 'searching'
    //   3. Backend returns { tracks[], artistMeta } -> state -> 'selecting_track'
    //   4. User selects a track -> musicSelectTrack() -> real <audio>.src = streamUrl
    //   5. Audio element drives playback state, currentTime, duration
    //
    // The element is the source of truth throughout: no control here changes
    // musicState directly, it calls play()/pause() and lets the resulting event
    // move the state. Otherwise the card can read PAUSED while audio keeps going.

    // One <audio> element for music (separate from radioAudio)
    const musicAudio = new Audio();
    musicAudio.preload = 'none';
    // Required for Web Audio analysis of the cross-origin stream; our proxy sends
    // CORS headers for exactly this reason.
    musicAudio.crossOrigin = 'anonymous';

    const musicAnalyser = attachAnalyser(musicAudio);
    const musicBins = musicAnalyser ? new Uint8Array(musicAnalyser.frequencyBinCount) : null;
    const musicBands = new Array(9).fill(0);

    musicAudio.addEventListener('timeupdate', () => {
        if (state.musicState !== 'playing' && state.musicState !== 'paused') return;
        const dur = musicAudio.duration;
        if (dur && isFinite(dur)) {
            state.musicDurationSec      = Math.round(dur);
            state.musicCurrentSec       = Math.round(musicAudio.currentTime);
            state.musicPlaybackProgress = musicAudio.currentTime / dur;
        }
    });
    musicAudio.addEventListener('playing', () => { state.musicState = 'playing'; });
    musicAudio.addEventListener('pause',   () => {
        if (state.musicState === 'playing') state.musicState = 'paused';
    });
    musicAudio.addEventListener('ended',   () => {
        state.musicState = 'paused';
        state.musicPlaybackProgress = 1.0;
    });
    musicAudio.addEventListener('error',   () => {
        if (musicAudio.getAttribute('src')) {
            state.musicSearchError = 'STREAM ERROR';
            state.musicState = 'paused';
        }
    });

    function musicStop() {
        musicAudio.pause();
        musicAudio.removeAttribute('src');
        musicAudio.load();
        state.musicCurrentStreamUrl = '';
        state.musicPlaybackProgress = 0;
        state.musicCurrentSec = 0;
        musicBands.fill(0);
    }

    // The middle control. What it does depends on where we are, and in every case
    // it acts on the audio element rather than on musicState — mirrors
    // MusicApp::contextAction().
    function musicContextAction() {
        if (state.musicState === 'selecting_track') {
            musicSelectTrack(state.musicSelectedIndex);
        } else if (state.musicState === 'playing') {
            musicAudio.pause();
        } else if (state.musicState === 'paused' && state.musicCurrentStreamUrl) {
            resumeAudioContext();
            musicAudio.play().catch(err => {
                console.warn('[Music] resume failed:', err);
                state.musicSearchError = 'PLAY ERROR';
            });
        }
        // idle_listening / searching: nothing to play yet.
    }

    function musicOpenVoiceWindow(seconds) {
        state.musicState = 'idle_listening';
        state.musicListeningTimer = seconds || MUSIC_LISTEN_WINDOW_S;
        state.musicSearchError = null;
    }

    // Mirrors MusicApp::stepSelection — a no-op outside the selection list, and
    // guarded against an empty result set (modulo 0 is NaN).
    function musicStepSelection(delta) {
        if (state.musicState !== 'selecting_track') return;
        const n = state.musicResults.length;
        if (n === 0) return;
        state.musicSelectedIndex = (state.musicSelectedIndex + delta + n) % n;
    }

    async function musicSearch(query) {
        if (!query || !query.trim()) return;
        state.musicState       = 'searching';
        state.musicSearchQuery = query.trim();
        state.musicSearchError = null;
        state.musicResults     = [];
        state.musicArtistMeta  = null;
        console.log('[Music] Searching backend for:', query);

        try {
            const resp = await fetch(
                `${CLOUD_HTTP_BASE}/api/music/search?q=${encodeURIComponent(query)}`
            );
            const body = await resp.json();
            if (!body.success) throw new Error(body.error || `HTTP ${resp.status}`);

            // Backend shape: { id, name, artist, durationSec, streamUrl, image, year }.
            // streamUrl is a path on our own Worker, not the upstream CDN — see
            // the /api/music/stream comment in server/src/index.js.
            state.musicResults = (body.tracks || [])
                .filter(t => t.streamUrl)
                .map(t => ({
                    name:        t.name   || 'Unknown',
                    artist:      t.artist || '',
                    durationSec: Number(t.durationSec) || 0,
                    streamUrl:   t.streamUrl.startsWith('/')
                                     ? CLOUD_HTTP_BASE + t.streamUrl
                                     : t.streamUrl,
                    image:       t.image  || ''
                }));

            state.musicArtistMeta = body.artistMeta || null;

            if (state.musicResults.length === 0) {
                // Reopening the window clears the error, so the reason is set after:
                // the recovery for a fruitless search is simply another search.
                musicOpenVoiceWindow();
                state.musicSearchError = 'NO RESULTS';
            } else {
                state.musicState          = 'selecting_track';
                state.musicListeningTimer = MUSIC_LISTEN_WINDOW_S;
                state.musicSelectedIndex  = 0;
            }
        } catch (err) {
            console.warn('[Music] search failed:', err);
            musicOpenVoiceWindow();
            state.musicSearchError = String(err.message || err).slice(0, 24).toUpperCase();
        }
    }

    function musicSelectTrack(index) {
        const track = state.musicResults[index];
        if (!track) return;
        state.musicSelectedIndex    = index;
        state.musicCurrentTitle     = track.name;
        state.musicCurrentArtist    = track.artist;
        state.musicDurationSec      = track.durationSec;
        state.musicCurrentSec       = 0;
        state.musicPlaybackProgress = 0;
        state.musicCurrentStreamUrl = track.streamUrl;
        state.musicSearchError      = null;

        resumeAudioContext();
        musicAudio.src = track.streamUrl;
        musicAudio.play().catch(err => {
            console.warn('[Music] audio play failed:', err);
            state.musicSearchError = 'PLAY ERROR';
            state.musicState = 'paused';
        });
        // Optimistic, like MusicApp::selectTrack: the 'playing' event confirms it
        // and the 'error' handler takes it back.
        state.musicState = 'playing';
    }

    function updateMusicState(dt) {
        // Mirrors MusicApp::onExit: the stream belongs to the app being looked at
        // and is torn down on the way out rather than left buffering.
        if (state.activeApp !== 'music') {
            if (state.musicCurrentStreamUrl) {
                musicStop();
                state.musicState = 'paused';
            }
            return;
        }

        state.musicAnimTime += dt;

        if (state.musicState === 'idle_listening') {
            if (state.musicListeningTimer > 0) {
                state.musicListeningTimer = Math.max(0, state.musicListeningTimer - dt);
            }
            // Window closing does not advance the state: with nothing searched
            // there is nothing to advance to.
        } else if (state.musicState === 'selecting_track') {
            state.musicListeningTimer -= dt;
            if (state.musicListeningTimer <= 0) {
                state.musicListeningTimer = 0;
                if (state.musicResults.length > 0) musicSelectTrack(0);
            }
        }
        // 'playing'/'paused' progress is driven by musicAudio events.

        sampleBands(musicAnalyser, musicBins, musicBands, state.musicState === 'playing');
    }

    // --- MUSIC RENDERER (pixel-matched to app_music.cpp) ---

    function renderMusicApp() {
        ctx.fillStyle = COLORS.DARK_BG;
        ctx.fillRect(0, 0, 240, 240);

        ctx.fillStyle = COLORS.CARD_BG;
        ctx.fillRect(0, 0, 240, 26);
        ctx.strokeStyle = COLORS.CARD_BORDER;
        ctx.lineWidth = 1;
        ctx.beginPath(); ctx.moveTo(0, 26); ctx.lineTo(240, 26); ctx.stroke();

        ctx.font = 'bold 10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText('CYBER MUSIC', 10, 17);

        ctx.font = '9px Orbitron, monospace';
        if (state.musicState === 'idle_listening') {
            ctx.fillStyle = state.musicListeningTimer > 0 ? COLORS.CYBER_ORANGE : COLORS.TEXT_MUTED;
            ctx.fillText(`MIC: ${Math.max(0, Math.ceil(state.musicListeningTimer))}s`, 162, 17);
        } else if (state.musicState === 'searching') {
            ctx.fillStyle = COLORS.CYBER_BLUE;
            ctx.fillText('SEARCHING...', 148, 17);
        } else if (state.musicState === 'selecting_track') {
            ctx.fillStyle = COLORS.CYBER_PURPLE;
            ctx.fillText(`SELECT: ${Math.ceil(state.musicListeningTimer)}s`, 140, 17);
        } else if (state.musicState === 'playing') {
            ctx.fillStyle = COLORS.CYBER_GREEN;
            ctx.fillText('[PLAYING]', 168, 17);
        } else {
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText('[PAUSED]', 172, 17);
        }

        switch (state.musicState) {
            case 'idle_listening':  renderMusicListeningState(); break;
            case 'searching':       renderMusicSearchingState(); break;
            case 'selecting_track': renderMusicSelectionState(); break;
            case 'playing':
            case 'paused':          renderMusicPlayerState();    break;
        }

        ctx.fillStyle = COLORS.CARD_BG;
        ctx.fillRect(0, 200, 240, 40);
        ctx.strokeStyle = COLORS.CARD_BORDER;
        ctx.lineWidth = 1;
        ctx.beginPath(); ctx.moveTo(0, 200); ctx.lineTo(240, 200); ctx.stroke();

        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_ORANGE;
        ctx.fillText('[MIC]', 15, 220);

        if (state.musicState === 'selecting_track') {
            ctx.fillStyle = COLORS.CYBER_PURPLE;
            ctx.fillText('[SELECT]', 98, 220);
        } else if (state.musicState === 'playing') {
            ctx.fillStyle = COLORS.WHITE;
            ctx.fillText('[PAUSE]', 100, 220);
        } else if (state.musicCurrentStreamUrl) {
            ctx.fillStyle = COLORS.CYBER_GREEN;
            ctx.fillText('[RESUME]', 98, 220);
        } else {
            // Nothing chosen yet, so pressing it does nothing — drawn muted.
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText('[PLAY]', 104, 220);
        }

        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText('[EXIT]', 184, 220);
    }

    function renderMusicListeningState() {
        const cx = 120, cy = 108;
        const pulse = Math.sin(state.musicAnimTime * 6.0) * 6.0;
        const radius = Math.round(36 + pulse);

        ctx.strokeStyle = COLORS.CYBER_PURPLE;
        ctx.lineWidth = 1.5;
        ctx.beginPath(); ctx.arc(cx, cy, radius + 8, 0, Math.PI * 2); ctx.stroke();
        ctx.strokeStyle = COLORS.CYBER_BLUE;
        ctx.beginPath(); ctx.arc(cx, cy, radius, 0, Math.PI * 2); ctx.stroke();
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.beginPath(); ctx.arc(cx, cy, Math.max(1, radius - 4), 0, Math.PI * 2); ctx.fill();

        ctx.font = 'bold 11px Orbitron, monospace';
        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText('VOICE', cx - 18, cy - 1);

        const secs = Math.max(0, Math.ceil(state.musicListeningTimer));
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = secs > 0 ? COLORS.CYBER_ORANGE : COLORS.TEXT_MUTED;
        ctx.fillText(secs > 0 ? `Listening... ${secs} s` : 'Tap [MIC 10s] to retry', 42, cy + 54);
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText('Say song title / artist name', 30, cy + 70);

        if (state.musicSearchError) {
            ctx.fillStyle = COLORS.CYBER_RED;
            ctx.font = '9px Orbitron, monospace';
            ctx.fillText(`ERR: ${state.musicSearchError}`, cx - 52, cy + 88);
        }
    }

    // Mirrors MusicApp::renderSearchingState — shows live query + backend name
    function renderMusicSearchingState() {
        const dots = '.'.repeat(1 + Math.floor(state.musicAnimTime * 2) % 3);
        ctx.font = '11px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText(`Searching${dots}`, 70, 90);

        if (state.musicSearchQuery) {
            ctx.font = 'bold 11px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.WHITE;
            const q = state.musicSearchQuery.length > 20
                ? state.musicSearchQuery.slice(0, 19) + '…'
                : state.musicSearchQuery;
            ctx.fillText(`"${q}"`, 70, 112);
        }

        ctx.font = '9px Orbitron, monospace';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText('audio + artist metadata', 52, 138);
    }

    // Mirrors MusicApp::renderTrackSelectionState — real backend results
    function renderMusicSelectionState() {
        const meta = state.musicArtistMeta;
        if (meta) {
            ctx.font = '8px Orbitron, monospace';
            ctx.fillStyle = COLORS.CYBER_PURPLE;
            const metaLine = [meta.genre, meta.country, meta.formedYear].filter(Boolean).join(' · ');
            ctx.fillText(metaLine.slice(0, 34), 10, 36);
        }

        ctx.font = '9px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_ORANGE;
        ctx.fillText(`SELECT: "${(state.musicSearchQuery || '').slice(0, 16)}"`, 10, 48);

        for (let i = 0; i < state.musicResults.length; i++) {
            const track = state.musicResults[i];
            const y = MUSIC_LIST_TOP + i * MUSIC_ROW_STEP;
            const selected = (i === state.musicSelectedIndex);

            ctx.fillStyle = selected ? '#060D20' : COLORS.CARD_BG;
            ctx.strokeStyle = selected ? COLORS.CYBER_GREEN : COLORS.CARD_BORDER;
            ctx.lineWidth = 1;
            ctx.beginPath(); ctx.roundRect(8, y, 224, MUSIC_ROW_H, 3); ctx.fill(); ctx.stroke();

            ctx.font = 'bold 10px Orbitron, monospace';
            ctx.fillStyle = selected ? COLORS.CYBER_GREEN : COLORS.CYBER_BLUE;
            ctx.fillText(`${i + 1}.`, 15, y + 13);

            ctx.font = '10px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.WHITE;
            const nameLabel = track.name.length > 21 ? track.name.slice(0, 20) + '…' : track.name;
            ctx.fillText(nameLabel, 34, y + 13);

            ctx.font = '8px Orbitron, monospace';
            ctx.fillStyle = COLORS.TEXT_MUTED;
            const dur = track.durationSec
                ? `${Math.floor(track.durationSec / 60)}:${String(track.durationSec % 60).padStart(2, '0')}`
                : '--:--';
            ctx.fillText(`${(track.artist || '').slice(0, 18)}  ${dur}`, 34, y + 25);
        }
    }

    // Mirrors MusicApp::renderPlayerState + renderSpectrumVisualizer
    // Progress and time are driven by musicAudio.currentTime via the 'timeupdate' event.
    function renderMusicPlayerState() {
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.strokeStyle = COLORS.CARD_BORDER;
        ctx.lineWidth = 1;
        ctx.beginPath(); ctx.roundRect(15, 36, 210, 76, 6); ctx.fill(); ctx.stroke();

        ctx.font = 'bold 12px Orbitron, sans-serif';
        ctx.fillStyle = COLORS.WHITE;
        const titleLabel = (state.musicCurrentTitle || '--').length > 18
            ? state.musicCurrentTitle.slice(0, 17) + '…'
            : (state.musicCurrentTitle || '--');
        ctx.fillText(titleLabel, 26, 55);

        ctx.font = '10px Orbitron, sans-serif';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        const artistLabel = (state.musicCurrentArtist || '').length > 22
            ? state.musicCurrentArtist.slice(0, 21) + '…'
            : (state.musicCurrentArtist || '');
        ctx.fillText(artistLabel, 26, 72);

        // Artist meta sub-line when the metadata upstream answered, otherwise the
        // stream status. No bitrate is claimed: nothing here measures one, and
        // the proxy passes through whatever the CDN happens to serve.
        const meta = state.musicArtistMeta;
        if (meta && (meta.genre || meta.country)) {
            ctx.font = '8px Orbitron, monospace';
            ctx.fillStyle = COLORS.CYBER_PURPLE;
            ctx.fillText([meta.genre, meta.country].filter(Boolean).join(' · ').slice(0, 28), 26, 86);
        } else {
            ctx.font = '9px Orbitron, monospace';
            ctx.fillStyle = state.musicSearchError ? COLORS.CYBER_RED : COLORS.CYBER_GREEN;
            ctx.fillText(state.musicSearchError || 'STREAMING', 26, 88);
        }

        // Progress bar driven by real audio currentTime
        const barX = 25, barY = 122, barW = 190, barH = 5;
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.fillRect(barX, barY, barW, barH);
        const fillW = Math.max(0, Math.floor(barW * Math.min(1, state.musicPlaybackProgress)));
        if (fillW > 0) {
            ctx.fillStyle = COLORS.CYBER_GREEN;
            ctx.fillRect(barX, barY, fillW, barH);
        }

        const fmt = s => `${String(Math.floor(s / 60)).padStart(2,'0')}:${String(s % 60).padStart(2,'0')}`;
        const cur = state.musicCurrentSec, dur = state.musicDurationSec;
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText(dur > 0 ? `${fmt(cur)} / ${fmt(dur)}` : `${fmt(cur)} / --:--`, 25, 138);

        // Spectrum visualizer. Real energy from the Web Audio analyser, like the
        // radio card: flat bars mean silence, not a broken animation.
        const numBars = musicBands.length;
        const specBarW = 14, specGap = 6, specStartX = 25, specStartY = 188;
        for (let i = 0; i < numBars; i++) {
            const norm = Math.max(0, Math.min(1, musicBands[i] || 0));
            const h = Math.max(3, Math.round(3 + norm * 23));
            const bx = specStartX + i * (specBarW + specGap);
            const by = specStartY - h;
            ctx.fillStyle = (i % 2 === 0) ? COLORS.CYBER_BLUE : COLORS.CYBER_PURPLE;
            ctx.fillRect(bx, by, specBarW, h);
        }

        if (state.musicSearchError === 'STREAM ERROR' || state.musicSearchError === 'PLAY ERROR') {
            ctx.font = '9px Orbitron, monospace';
            ctx.fillStyle = COLORS.CYBER_RED;
            ctx.fillText(`⚠ ${state.musicSearchError}`, 80, 158);
        }
    }

    // --- RADIO STATE (mirrors core::RadioManager) ---
    //
    // Unlike the firmware, the browser already has an MP3 decoder and an audio
    // output, so this plays for real: resolve the preset through the Worker, hand
    // the URL to an <audio> element, and read the spectrum off a Web Audio
    // AnalyserNode. The state names still match core::RadioPlaybackState so the
    // two front-ends stay comparable.

    // Defaults to the deployed Worker. For local development start
    // `npx wrangler dev --port 8799` in server/ and open the simulator with
    // ?api=http://127.0.0.1:8799
    const RADIO_API_BASE =
        new URLSearchParams(location.search).get('api') || CLOUD_HTTP_BASE;

    // One element per source for the whole session; see the shared audio graph
    // above for why the analyser is attached exactly once.
    const radioAudio = new Audio();
    radioAudio.preload = 'none';
    // Required for Web Audio analysis of a cross-origin stream. Every station in
    // the catalogue sends CORS (the proxied ones via our own Worker), so this is
    // safe; without it the analyser would read all zeros while audio still played.
    radioAudio.crossOrigin = 'anonymous';

    const analyser = attachAnalyser(radioAudio);
    const freqBins = analyser ? new Uint8Array(analyser.frequencyBinCount) : null;
    const bandEnergy = new Array(8).fill(0);
    let resolveToken = 0; // guards against a slow resolve landing after a station change

    function radioSetError(why) {
        console.warn('[radio]', why);
        state.radioState = 'error';
        state.radioError = why;
        state.radioStateTime = 0;
    }

    async function radioBeginConnect() {
        state.radioState = 'connecting';
        state.radioStateTime = 0;
        state.radioError = null; // a new attempt must not inherit the last failure

        const preset = state.radioPresets[state.activeRadioIndex];
        const token = ++resolveToken;

        resumeAudioContext();

        try {
            const res = await fetch(
                `${RADIO_API_BASE}/api/radio/resolve?id=${encodeURIComponent(preset.id)}`);
            const body = await res.json();
            if (token !== resolveToken) return; // station changed while we waited
            if (!body.success) { radioSetError(body.error || 'RESOLVE FAILED'); return; }

            // A proxied result is a path on the backend, matching what the firmware
            // does in net::parseResolveResponse.
            const url = body.url.startsWith('/') ? RADIO_API_BASE + body.url : body.url;
            state.radioEpisode = body.episodeTitle || null;

            radioAudio.src = url;
            await radioAudio.play();
        } catch (err) {
            if (token !== resolveToken) return;
            radioSetError(String(err.name || err));
        }
    }

    function radioStop() {
        resolveToken++;
        radioAudio.pause();
        radioAudio.removeAttribute('src');
        radioAudio.load();
        state.radioState = 'stopped';
        state.radioStateTime = 0;
        bandEnergy.fill(0);
    }

    function radioTogglePlayPause() {
        if (state.radioState === 'playing' || state.radioState === 'connecting') {
            radioAudio.pause();
            state.radioState = 'paused';
            state.radioStateTime = 0;
        } else {
            radioBeginConnect();
        }
    }

    function radioIsAudible() { return state.radioState === 'playing'; }

    // The element is the source of truth for what is actually audible; these only
    // mirror it into the state the UI reads.
    radioAudio.addEventListener('playing', () => { state.radioState = 'playing'; state.radioStateTime = 0; });
    radioAudio.addEventListener('waiting', () => { if (state.radioState === 'playing') state.radioState = 'connecting'; });
    radioAudio.addEventListener('ended',   () => { radioSetError('EPISODE ENDED'); });
    radioAudio.addEventListener('error',   () => {
        if (radioAudio.getAttribute('src')) radioSetError('STREAM ERROR');
    });

    // Read-only hook for browser automation (see the radio smoke test). Exposes
    // what is actually happening to the audio elements, so a test can tell real
    // playback from a UI that merely looks right — which is the whole reason it
    // exists, and why music needs the same treatment.
    window.__simDebug = {
        select: (i) => { state.activeRadioIndex = i; radioBeginConnect(); },
        state: () => state.radioState,
        error: () => state.radioError,
        episode: () => state.radioEpisode,
        currentTime: () => radioAudio.currentTime,
        src: () => radioAudio.currentSrc,
        bands: () => bandEnergy.slice(),

        music: {
            search: (q) => musicSearch(q),
            select: (i) => musicSelectTrack(i),
            toggle: () => musicContextAction(),
            state: () => state.musicState,
            error: () => state.musicSearchError,
            results: () => state.musicResults.map(t => ({ name: t.name, artist: t.artist })),
            // The element, not the state: `paused === false` is the only proof
            // that the [PAUSE] button did anything.
            paused: () => musicAudio.paused,
            currentTime: () => musicAudio.currentTime,
            src: () => musicAudio.currentSrc,
            bands: () => musicBands.slice()
        }
    };

    function updateRadioState(dt) {
        // Mirrors RadioApp::onEnter/onExit: the stream belongs to the app being
        // looked at, and is torn down on the way out rather than left buffering.
        if (state.activeApp !== 'radio') {
            if (state.radioState !== 'stopped') radioStop();
            return;
        }
        if (state.radioState === 'stopped') {
            radioBeginConnect();
            return;
        }

        state.radioStateTime += dt;
        sampleBands(analyser, freqBins, bandEnergy, radioIsAudible());
    }

    const RADIO_STATUS = {
        playing:    { text: 'ON AIR',        color: () => COLORS.CYBER_GREEN },
        connecting: { text: 'CONNECTING...', color: () => COLORS.CYBER_BLUE },
        paused:     { text: 'PAUSED',        color: () => COLORS.CYBER_ORANGE },
        error:      { text: 'ERROR',         color: () => COLORS.CYBER_RED },
        stopped:    { text: 'STOPPED',       color: () => COLORS.TEXT_MUTED }
    };

    function radioStatus() {
        const s = RADIO_STATUS[state.radioState] || RADIO_STATUS.stopped;
        // Show what actually went wrong rather than a generic label.
        if (state.radioState === 'error' && state.radioError) {
            return { text: String(state.radioError).slice(0, 16).toUpperCase(), color: s.color };
        }
        return s;
    }

    // --- RENDERERS ---
    function renderRadioApp() {
        renderCyberBackground();
        renderRadioHeader();
        if (state.radioView === 'list') {
            renderRadioList();
        } else {
            renderRadioNowPlaying();
        }
    }

    // Shared header. The whole strip (y < 28) is a touch target that toggles
    // between the now-playing card and the station list.
    function renderRadioHeader() {
        const inList = state.radioView === 'list';

        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText(inList ? 'STATION LIST' : 'CYBER RADIO', 10, 18);

        const idxText = `[${state.activeRadioIndex + 1}/${state.radioPresets.length}]`;
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText(idxText, 122, 18);

        // View-toggle affordance, so the tap target is discoverable.
        ctx.font = '9px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_PURPLE;
        ctx.fillText(inList ? 'NOW >' : 'LIST >', 174, 18);

        // Status LED
        ctx.fillStyle = radioStatus().color();
        ctx.beginPath();
        ctx.arc(222, 14, 4, 0, Math.PI * 2);
        ctx.fill();
    }

    // Scrollable-free 6-row station list. Rows are RADIO_ROW_H tall starting at
    // RADIO_LIST_TOP; tap a row to select + play it and jump back to now-playing.
    function renderRadioList() {
        for (let i = 0; i < state.radioPresets.length; i++) {
            const preset = state.radioPresets[i];
            const ry = RADIO_LIST_TOP + i * RADIO_ROW_H;
            const active = i === state.activeRadioIndex;

            ctx.fillStyle = COLORS.CARD_BG;
            ctx.strokeStyle = active ? COLORS.CYBER_BLUE : COLORS.CARD_BORDER;
            drawRoundRect(10, ry, 220, RADIO_ROW_H - 2, 4, true, true);

            // Active marker: filled bar on the left edge of the row.
            if (active) {
                ctx.fillStyle = radioStatus().color();
                drawRoundRect(10, ry, 3, RADIO_ROW_H - 2, 1, true, false);
            }

            ctx.font = '9px Orbitron, monospace';
            ctx.fillStyle = active ? COLORS.CYBER_BLUE : COLORS.TEXT_MUTED;
            ctx.fillText(`${i + 1}`, 20, ry + 13);

            ctx.font = 'bold 11px Orbitron, sans-serif';
            ctx.fillStyle = active ? COLORS.WHITE : COLORS.TEXT_MUTED;
            ctx.fillText(preset.name, 34, ry + 13);

            ctx.font = '8px Orbitron, monospace';
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText(preset.category, 34, ry + 24);
        }

        // Footer: back to the now-playing view.
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.strokeStyle = COLORS.CYBER_BLUE;
        drawRoundRect(10, RADIO_LIST_FOOTER_Y, 220, 26, 6, true, true);
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText('< NOW PLAYING', 74, RADIO_LIST_FOOTER_Y + 17);
    }

    function renderRadioNowPlaying() {
        const preset = state.radioPresets[state.activeRadioIndex];

        // Main Card
        drawCyberCard(10, 28, 220, 95, "NOW STREAMING", COLORS.CYBER_BLUE);

        // Category Tag: purple outline + purple text keeps contrast against CARD_BG.
        ctx.strokeStyle = COLORS.CYBER_PURPLE;
        drawRoundRect(22, 50, 108, 16, 4, false, true);
        ctx.font = '9px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_PURPLE;
        ctx.fillText(preset.category, 28, 62);

        // Station Name
        ctx.font = 'bold 12px Orbitron, sans-serif';
        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText(preset.name, 22, 84);

        // Bitrate info + live status, in the colour the header LED is using.
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText(`${preset.bitrate} ${preset.codec}`, 22, 104);
        ctx.fillStyle = radioStatus().color();
        ctx.fillText(radioStatus().text, 110, 104);

        // Spectrum Visualizer Card
        drawCyberCard(10, 128, 220, 64, "", COLORS.CARD_BORDER);

        const bands = 8;
        const barMargin = 6;
        const barWidth = (220 - barMargin * (bands + 1)) / bands;
        const maxHeight = 46;

        for (let i = 0; i < bands; i++) {
            // Real energy from the Web Audio analyser. Flat bars mean silence,
            // not a broken animation.
            const heightNorm = Math.max(0.02, Math.min(1.0, bandEnergy[i] || 0));
            const barH = heightNorm * maxHeight;
            const bx = 10 + barMargin + i * (barWidth + barMargin);
            const by = 128 + 56 - barH;

            let barColor = COLORS.CYBER_BLUE;
            if (i % 3 === 1) barColor = COLORS.CYBER_GREEN;
            if (i % 3 === 2) barColor = COLORS.CYBER_PURPLE;

            ctx.fillStyle = barColor;
            drawRoundRect(bx, by, barWidth, barH, 2, true, false);
        }

        // Bottom Controls
        // Prev
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.strokeStyle = COLORS.CARD_BORDER;
        drawRoundRect(10, 198, 60, 34, 6, true, true);
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText('< PREV', 18, 219);

        // Play / Pause. Filled only while audio is actually flowing, so CONNECTING
        // and ERROR do not read as playback.
        const onAir = radioIsAudible();
        const accent = radioStatus().color();
        ctx.fillStyle = onAir ? COLORS.CYBER_BLUE : COLORS.CARD_BG;
        ctx.strokeStyle = accent;
        drawRoundRect(80, 198, 80, 34, 6, true, true);

        let label = 'PLAY >';
        if (onAir) label = 'PAUSE ||';
        else if (state.radioState === 'connecting') label = '...';
        else if (state.radioState === 'error') label = 'RETRY';

        ctx.fillStyle = onAir ? COLORS.DARK_BG : accent;
        ctx.fillText(label, 94, 219);

        // Next
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.strokeStyle = COLORS.CARD_BORDER;
        drawRoundRect(170, 198, 60, 34, 6, true, true);
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText('NEXT >', 180, 219);
    }
    function renderDashboardApp() {
        renderCyberBackground();
        renderHeader();

        switch (state.cardIndex) {
            case 0: renderClockCard(); break;
            case 1: renderTelemetryCard(); break;
            case 2: renderWeatherCard(); break;
            case 3: renderLauncherCard(); break;
        }
        renderDots();
    }

    function renderCyberBackground() {
        ctx.fillStyle = COLORS.DARK_BG;
        ctx.fillRect(0, 0, 240, 240);

        ctx.strokeStyle = 'rgba(0, 255, 204, 0.05)';
        ctx.lineWidth = 1;
        for (let x = 0; x < 240; x += 24) {
            ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, 240); ctx.stroke();
        }
        for (let y = 0; y < 240; y += 24) {
            ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(240, y); ctx.stroke();
        }
    }

    function renderHeader() {
        ctx.font = '10px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText('WIFI', 12, 16);
        ctx.fillStyle = COLORS.CYBER_GREEN;
        ctx.fillText(`${state.battery}%`, 195, 16);
    }

    function renderDots() {
        const startX = 96, y = 226;
        for (let i = 0; i < state.totalCards; i++) {
            ctx.beginPath();
            ctx.arc(startX + i * 16, y, i === state.cardIndex ? 4 : 2, 0, Math.PI * 2);
            ctx.fillStyle = i === state.cardIndex ? COLORS.CYBER_BLUE : COLORS.CARD_BORDER;
            ctx.fill();
        }
    }

    // Rounded rect helper mirroring GfxCanvas::drawRoundRect / fillRoundRect.
    // Caller sets ctx.fillStyle / ctx.strokeStyle before calling.
    function drawRoundRect(x, y, w, h, r, fill, stroke) {
        const rr = Math.max(0, Math.min(r, w / 2, h / 2));
        ctx.beginPath();
        ctx.roundRect(x, y, w, h, rr);
        if (fill) ctx.fill();
        if (stroke) { ctx.lineWidth = 1; ctx.stroke(); }
    }

    function drawCyberCard(x, y, w, h, title, accentColor) {
        ctx.fillStyle = COLORS.CARD_BG;
        ctx.strokeStyle = COLORS.CARD_BORDER;
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.roundRect(x, y, w, h, 8);
        ctx.fill();
        ctx.stroke();

        ctx.strokeStyle = accentColor;
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(x + 12, y);
        ctx.lineTo(x + w - 12, y);
        ctx.stroke();

        ctx.font = 'bold 11px Orbitron, sans-serif';
        ctx.fillStyle = accentColor;
        ctx.fillText(title, x + 12, y + 18);
    }

    function renderClockCard() {
        drawCyberCard(12, 28, 216, 184, 'DESK CHRONO', COLORS.CYBER_BLUE);

        const now = new Date();
        const hrs = String(now.getHours()).padStart(2, '0');
        const mins = String(now.getMinutes()).padStart(2, '0');
        const secs = String(now.getSeconds()).padStart(2, '0');

        ctx.font = 'bold 26px Orbitron, monospace';
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillText(`${hrs}:${mins}:${secs}`, 32, 90);

        const weeks = ['SUN', 'MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT'];
        const dateStr = `${now.getFullYear()}-${String(now.getMonth()+1).padStart(2,'0')}-${String(now.getDate()).padStart(2,'0')} [${weeks[now.getDay()]}]`;
        ctx.font = '11px Rajdhani, monospace';
        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText(dateStr, 34, 125);

        const pulse = (Math.sin(state.uptime * 3) + 1) / 2;
        ctx.fillStyle = COLORS.CARD_BORDER;
        ctx.fillRect(24, 155, 192, 4);
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillRect(24, 155, 192 * pulse, 4);
    }

    function renderTelemetryCard() {
        drawCyberCard(12, 28, 216, 184, 'TELEMETRY', COLORS.CYBER_PURPLE);
        ctx.font = '12px Orbitron, sans-serif';
        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText(`CPU USAGE: ${state.cpuUsage.toFixed(1)}%`, 24, 62);
        ctx.fillStyle = COLORS.CARD_BORDER;
        ctx.fillRect(24, 74, 164, 10);
        ctx.fillStyle = state.cpuUsage > 80 ? COLORS.CYBER_RED : COLORS.CYBER_GREEN;
        ctx.fillRect(26, 76, (state.cpuUsage / 100) * 160, 6);

        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText(`FREE RAM: ${state.freeRamKb} KB`, 24, 110);
        ctx.fillStyle = COLORS.CARD_BORDER;
        ctx.fillRect(24, 122, 164, 10);
        ctx.fillStyle = COLORS.CYBER_BLUE;
        ctx.fillRect(26, 124, (state.freeRamKb / state.totalRamKb) * 160, 6);

        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText(`UPTIME: ${Math.floor(state.uptime)} s`, 24, 158);
    }

    function renderWeatherCard() {
        drawCyberCard(12, 28, 216, 184, 'ENVIRONMENT', COLORS.CYBER_GREEN);

        const w = state.weather;
        if (!w) {
            // No invented placeholder readings here: an empty card is honest, a
            // plausible 26 °C is not.
            ctx.font = '12px Rajdhani, sans-serif';
            ctx.fillStyle = state.weatherError ? COLORS.CYBER_RED : COLORS.TEXT_MUTED;
            ctx.fillText(state.weatherError ? 'WEATHER LINK DOWN' : 'SYNCING...', 24, 62);
            if (state.weatherError) {
                ctx.font = '10px Rajdhani, sans-serif';
                ctx.fillStyle = COLORS.TEXT_MUTED;
                ctx.fillText(state.weatherError.slice(0, 30), 24, 86);
            }
            return;
        }

        ctx.font = '12px Rajdhani, sans-serif';
        ctx.fillStyle = COLORS.CYBER_GREEN;
        ctx.fillText(`${w.city} | ${w.condition}`, 24, 62);

        ctx.font = 'bold 32px Orbitron, sans-serif';
        ctx.fillStyle = COLORS.WHITE;
        ctx.fillText(`${w.tempC} °C`, 24, 98);

        ctx.font = '12px Rajdhani, sans-serif';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText(`HUMIDITY: ${w.humidity}%`, 24, 130);
        ctx.fillStyle = COLORS.CYBER_BLUE;
        // Air quality comes from a second upstream host that can miss on its own.
        ctx.fillText(w.pm25 == null ? 'AQI: N/A' : `AQI: ${w.airQuality} (${w.pm25})`, 24, 154);
    }

    function renderLauncherCard() {
        drawCyberCard(12, 28, 216, 184, 'SCIENCE LAB LAUNCHER', COLORS.CYBER_ORANGE);
        drawLauncherItem(24, 60, '> 1. SOLAR SYSTEM 2D', COLORS.CYBER_BLUE);
        drawLauncherItem(24, 100, '> 2. DOUBLE PENDULUM', COLORS.CYBER_PURPLE);
        drawLauncherItem(24, 140, '> 3. VOICE ASSISTANT', COLORS.CYBER_GREEN);
    }

    function drawLauncherItem(x, y, label, color) {
        ctx.fillStyle = COLORS.CARD_BORDER;
        ctx.beginPath(); ctx.roundRect(x, y, 192, 32, 4); ctx.fill();
        ctx.font = '12px Orbitron, sans-serif';
        ctx.fillStyle = color;
        ctx.fillText(label, x + 12, y + 20);
    }

    function renderScienceApp() {
        ctx.fillStyle = COLORS.DARK_BG;
        ctx.fillRect(0, 0, 240, 240);

        if (state.scienceMode === 0) {
            ctx.font = '10px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.CYBER_BLUE;
            ctx.fillText('LAB: SOLAR SYSTEM 2D', 10, 16);
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText('[TAP TO SWITCH LAB MODE]', 10, 232);

            const cx = 120, cy = 120;
            ctx.beginPath(); ctx.arc(cx, cy, 12, 0, Math.PI * 2);
            ctx.fillStyle = '#ffaa00'; ctx.fill();

            const planets = [
                { r: 32, speed: 2.4, size: 4, color: '#a6a6a6' },
                { r: 54, speed: 1.6, size: 5, color: '#e3bb76' },
                { r: 76, speed: 1.0, size: 6, color: '#00bfff' },
                { r: 96, speed: 0.7, size: 5, color: '#ff4500' }
            ];

            planets.forEach(p => {
                ctx.beginPath(); ctx.arc(cx, cy, p.r, 0, Math.PI * 2);
                ctx.strokeStyle = COLORS.CARD_BORDER; ctx.stroke();
                const angle = state.uptime * p.speed;
                const px = cx + Math.cos(angle) * p.r;
                const py = cy + Math.sin(angle) * p.r;
                ctx.beginPath(); ctx.arc(px, py, p.size, 0, Math.PI * 2);
                ctx.fillStyle = p.color; ctx.fill();
            });
        } else if (state.scienceMode === 1) {
            ctx.font = '10px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.CYBER_GREEN;
            ctx.fillText('LAB: FOURIER EPICYCLE', 10, 16);
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText('[TAP TO SWITCH LAB MODE]', 10, 232);

            const cx = 120, cy = 120;
            ctx.beginPath(); ctx.arc(cx, cy, 50, 0, Math.PI * 2);
            ctx.strokeStyle = COLORS.CARD_BORDER; ctx.stroke();

            const px = cx + Math.cos(state.fourierTime) * 50;
            const py = cy + Math.sin(state.fourierTime) * 50;
            ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(px, py);
            ctx.strokeStyle = COLORS.CYBER_BLUE; ctx.stroke();
            ctx.beginPath(); ctx.arc(px, py, 5, 0, Math.PI * 2);
            ctx.fillStyle = COLORS.CYBER_GREEN; ctx.fill();
        } else {
            ctx.font = '10px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.CYBER_PURPLE;
            ctx.fillText('LAB: CHAOS PENDULUM', 10, 16);
            ctx.fillStyle = COLORS.TEXT_MUTED;
            ctx.fillText('[TAP TO SWITCH LAB MODE]', 10, 232);

            const cx = 120, cy = 90;
            const p = state.pendulum;

            // --- Real physics: semi-implicit Euler (matches firmware core/chaos.h) ---
            const ARM1 = 45, ARM2 = 40, M1 = 10, M2 = 10, G = 9.8;
            const DAMPING = 0.999, SIM_SPEED = 3.0;
            const eff_dt = (1 / 60) * SIM_SPEED; // fixed timestep matching ~60fps

            const dTheta  = p.theta1 - p.theta2;
            const cosD = Math.cos(dTheta), sinD = Math.sin(dTheta);
            const denom = 2 * M1 + M2 - M2 * Math.cos(2 * dTheta);

            const num1 = -G * (2 * M1 + M2) * Math.sin(p.theta1)
                         - M2 * G * Math.sin(p.theta1 - 2 * p.theta2)
                         - 2 * sinD * M2 * (p.omega2 * p.omega2 * ARM2
                           + p.omega1 * p.omega1 * ARM1 * cosD);
            const alpha1 = num1 / (ARM1 * denom);

            const num2 = 2 * sinD * (p.omega1 * p.omega1 * ARM1 * (M1 + M2)
                         + G * (M1 + M2) * Math.cos(p.theta1)
                         + p.omega2 * p.omega2 * ARM2 * M2 * cosD);
            const alpha2 = num2 / (ARM2 * denom);

            // Semi-implicit Euler: update omega first, then theta
            p.omega1 = (p.omega1 + alpha1 * eff_dt) * DAMPING;
            p.omega2 = (p.omega2 + alpha2 * eff_dt) * DAMPING;
            p.theta1 += p.omega1 * eff_dt;
            p.theta2 += p.omega2 * eff_dt;

            const x1 = cx + ARM1 * Math.sin(p.theta1);
            const y1 = cy + ARM1 * Math.cos(p.theta1);
            const x2 = x1 + ARM2 * Math.sin(p.theta2);
            const y2 = y1 + ARM2 * Math.cos(p.theta2);

            // Append to trail ring buffer (max 70 points)
            p.trail.push({ x: x2, y: y2 });
            if (p.trail.length > 70) p.trail.shift();

            // Draw trail
            ctx.lineWidth = 1;
            for (let i = 1; i < p.trail.length; i++) {
                const alpha = i / p.trail.length;
                ctx.strokeStyle = `rgba(187, 0, 255, ${alpha * 0.8})`;
                ctx.beginPath();
                ctx.moveTo(p.trail[i - 1].x, p.trail[i - 1].y);
                ctx.lineTo(p.trail[i].x, p.trail[i].y);
                ctx.stroke();
            }

            ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(x1, y1); ctx.lineTo(x2, y2);
            ctx.strokeStyle = COLORS.WHITE; ctx.lineWidth = 2; ctx.stroke();
            ctx.beginPath(); ctx.arc(x1, y1, 5, 0, Math.PI * 2); ctx.fillStyle = COLORS.CYBER_BLUE; ctx.fill();
            ctx.beginPath(); ctx.arc(x2, y2, 6, 0, Math.PI * 2); ctx.fillStyle = COLORS.CYBER_PURPLE; ctx.fill();
        }
    }

    function renderReminderApp() {
        renderCyberBackground();
        drawCyberCard(12, 10, 216, 220, 'DAILY REMINDERS', COLORS.CYBER_BLUE);

        state.reminders.forEach((item, idx) => {
            const y = 44 + idx * 40;
            ctx.fillStyle = idx === state.selectedReminderIndex ? COLORS.CARD_BORDER : COLORS.CARD_BG;
            ctx.beginPath(); ctx.roundRect(20, y, 200, 34, 4); ctx.fill();

            ctx.font = '12px Orbitron, sans-serif';
            ctx.fillStyle = COLORS.CYBER_BLUE;
            ctx.fillText(item.time, 28, y + 20);

            ctx.fillStyle = item.enabled ? COLORS.WHITE : COLORS.TEXT_MUTED;
            ctx.fillText(item.title, 80, y + 20);

            ctx.beginPath(); ctx.arc(204, y + 17, 4, 0, Math.PI * 2);
            ctx.fillStyle = item.enabled ? COLORS.CYBER_GREEN : COLORS.CYBER_RED;
            ctx.fill();
        });

        ctx.font = '10px Rajdhani, sans-serif';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText('[TAP TO TOGGLE ALARM STATUS]', 24, 222);
    }

    function renderVoiceApp() {
        renderCyberBackground();

        const stateStrs = [
            'IDLE (SAY "XIAOZHI")',
            'LISTENING...',
            `THINKING${state.thinkingAnimDots}`,
            'SPEAKING...'
        ];
        const stateColors = [COLORS.CYBER_BLUE, COLORS.CYBER_GREEN, COLORS.CYBER_PURPLE, COLORS.CYBER_ORANGE];

        drawCyberCard(12, 10, 216, 220, 'AI VOICE ASSISTANT', stateColors[state.voiceState]);

        ctx.font = '11px Orbitron, sans-serif';
        ctx.fillStyle = stateColors[state.voiceState];
        ctx.fillText(stateStrs[state.voiceState], 24, 42);

        // Dynamic Audio Waveform
        const waveY = 80;
        ctx.strokeStyle = stateColors[state.voiceState];
        ctx.lineWidth = 2;
        for (let x = 24; x < 216; x += 4) {
            let amp = 3;
            if (state.voiceState === 1) amp = 18;
            else if (state.voiceState === 2) amp = 10;
            else if (state.voiceState === 3) amp = 24;

            const wave = Math.sin(state.uptime * 6 + x * 0.1) * amp;
            ctx.beginPath(); ctx.moveTo(x, waveY); ctx.lineTo(x, waveY + wave); ctx.stroke();
        }

        // Dialog Bubbles with Optimistic Loading support
        state.dialogs.forEach((d, idx) => {
            const y = 115 + idx * 46;
            ctx.fillStyle = COLORS.CARD_BG;
            ctx.strokeStyle = (d.text.includes("正在思考")) ? COLORS.CYBER_PURPLE : COLORS.CARD_BORDER;
            ctx.beginPath(); ctx.roundRect(24, y, 192, 38, 4); ctx.fill(); ctx.stroke();

            ctx.font = '10px Orbitron, sans-serif';
            ctx.fillStyle = d.sender === 'AI' ? COLORS.CYBER_BLUE : COLORS.CYBER_GREEN;
            ctx.fillText(d.sender, 32, y + 14);

            ctx.font = '11px Rajdhani, sans-serif';
            ctx.fillStyle = (d.text.includes("正在思考")) ? COLORS.CYBER_PURPLE : COLORS.WHITE;
            ctx.fillText(d.text, 32, y + 28);
        });

        ctx.font = '10px Rajdhani, sans-serif';
        ctx.fillStyle = COLORS.TEXT_MUTED;
        ctx.fillText('[HOLD MIC BUTTON TO SPEAK]', 24, 222);
    }

    // --- EVENT LISTENERS ---
    const routerBtns = document.querySelectorAll('.router-btn');
    routerBtns.forEach(btn => {
        btn.addEventListener('click', () => {
            routerBtns.forEach(b => b.classList.remove('active'));
            btn.classList.add('active');
            state.activeApp = btn.dataset.app;
        });
    });

    const micBtn = document.getElementById('micRecordBtn');
    if (micBtn) {
        micBtn.addEventListener('mousedown', () => {
            if (recognition) {
                try { recognition.start(); } catch (e) {}
            }
        });
        micBtn.addEventListener('mouseup', () => {
            if (recognition) {
                try { recognition.stop(); } catch (e) {}
            }
        });
    }

    const ttsBtn = document.getElementById('ttsToggleBtn');
    if (ttsBtn) {
        ttsBtn.addEventListener('click', () => {
            state.ttsEnabled = !state.ttsEnabled;
            ttsBtn.classList.toggle('active', state.ttsEnabled);
            ttsBtn.textContent = state.ttsEnabled ? "🔊 真实语音朗读: 已开启" : "🔇 真实语音朗读: 已关闭";
        });
    }

    document.getElementById('swipeLeftBtn').addEventListener('click', handleSwipeNext);
    document.getElementById('swipeRightBtn').addEventListener('click', handleSwipePrev);
    document.getElementById('swipeUpBtn').addEventListener('click', handleSwipeUp);
    document.getElementById('tapScreenBtn').addEventListener('click', handleTapAction);

    document.getElementById('btnBoot').addEventListener('click', () => {
        state.activeApp = 'dashboard';
        state.cardIndex = 0;
        updateActiveRouterBtn();
    });

    document.getElementById('btnPwr').addEventListener('click', () => {
        const apps = ['dashboard', 'science', 'reminder', 'voice', 'radio', 'music'];
        const currentIdx = apps.indexOf(state.activeApp);
        state.activeApp = apps[(currentIdx + 1) % apps.length];
        updateActiveRouterBtn();
    });

    canvas.addEventListener('click', (e) => {
        const rect = canvas.getBoundingClientRect();
        const x = (e.clientX - rect.left) * (240 / rect.width);
        const y = (e.clientY - rect.top) * (240 / rect.height);

        if (state.activeApp === 'radio') {
            // Header strip toggles between now-playing and the station list.
            if (y < 28) {
                state.radioView = state.radioView === 'list' ? 'now' : 'list';
            } else if (state.radioView === 'list') {
                if (y >= RADIO_LIST_FOOTER_Y) {
                    state.radioView = 'now';
                } else if (y >= RADIO_LIST_TOP) {
                    const row = Math.floor((y - RADIO_LIST_TOP) / RADIO_ROW_H);
                    if (row >= 0 && row < state.radioPresets.length) {
                        state.activeRadioIndex = row;
                        radioBeginConnect();
                        state.radioView = 'now';
                    }
                }
            } else if (y >= 195) {
                if (x < 75) {
                    state.activeRadioIndex = (state.activeRadioIndex - 1 + state.radioPresets.length) % state.radioPresets.length;
                    radioBeginConnect();
                } else if (x >= 75 && x <= 165) {
                    radioTogglePlayPause();
                } else {
                    state.activeRadioIndex = (state.activeRadioIndex + 1) % state.radioPresets.length;
                    radioBeginConnect();
                }
            } else {
                radioTogglePlayPause();
            }
        } else if (state.activeApp === 'music') {
            // Mirrors MusicApp::handleTap(x, y) — same constants on both sides.
            if (state.musicState === 'selecting_track' &&
                y >= MUSIC_LIST_TOP && y < MUSIC_CONTROLS_Y) {
                const index = Math.floor((y - MUSIC_LIST_TOP) / MUSIC_ROW_STEP);
                if (index >= 0 && index < state.musicResults.length) {
                    musicSelectTrack(index);
                }
            } else if (y >= MUSIC_CONTROLS_Y) {
                if (x < MUSIC_BTN_MIC_MAX) {
                    musicOpenVoiceWindow();
                } else if (x < MUSIC_BTN_PLAY_MAX) {
                    musicContextAction();
                }
                // Beyond that is [EXIT], which the router owns.
            }
        }
    });

    function handleSwipeNext() {
        if (state.activeApp === 'dashboard') {
            state.cardIndex = (state.cardIndex + 1) % state.totalCards;
        } else if (state.activeApp === 'reminder') {
            state.selectedReminderIndex = (state.selectedReminderIndex + 1) % state.reminders.length;
        } else if (state.activeApp === 'radio') {
            radioStep(1);
        } else if (state.activeApp === 'music') {
            musicStepSelection(1);
        }
    }

    function handleSwipePrev() {
        if (state.activeApp === 'dashboard') {
            state.cardIndex = (state.cardIndex - 1 + state.totalCards) % state.totalCards;
        } else if (state.activeApp === 'radio') {
            radioStep(-1);
        } else if (state.activeApp === 'music') {
            musicStepSelection(-1);
        }
    }

    // Mirrors RadioApp's SWIPE_UP handling: on the button-only boards this is
    // the only way to reach the station list, since presses carry no coordinates.
    function handleSwipeUp() {
        if (state.activeApp === 'radio') {
            state.radioView = state.radioView === 'list' ? 'now' : 'list';
        }
    }

    // In the list view a swipe only moves the highlight; in now-playing it
    // switches station and starts playback.
    function radioStep(delta) {
        const n = state.radioPresets.length;
        state.activeRadioIndex = (state.activeRadioIndex + delta + n) % n;
        if (state.radioView !== 'list') radioBeginConnect();
    }

    function handleTapAction() {
        if (state.activeApp === 'science') {
            state.scienceMode = (state.scienceMode + 1) % 3;
        } else if (state.activeApp === 'reminder') {
            const item = state.reminders[state.selectedReminderIndex];
            if (item) item.enabled = !item.enabled;
        } else if (state.activeApp === 'radio') {
            if (state.radioView === 'list') {
                // Confirm the highlighted station and return to now-playing.
                radioBeginConnect();
                state.radioView = 'now';
            } else {
                radioTogglePlayPause();
            }
        } else if (state.activeApp === 'music') {
            musicContextAction();
        } else if (state.activeApp === 'voice') {
            const prompts = [
                "为我创作一首关于赛博星空的诗",
                "提醒我下午3点开会",
                "删掉下午的会议",
                "开启太阳系模拟实验室",
                "查询阿德莱德今天的天气"
            ];
            const randomPrompt = prompts[Math.floor(Math.random() * prompts.length)];
            triggerOptimisticVoicePrompt(randomPrompt);
        } else if (state.activeApp === 'dashboard') {
            state.cardIndex = (state.cardIndex + 1) % state.totalCards;
        }
    }

    function updateActiveRouterBtn() {
        routerBtns.forEach(btn => {
            btn.classList.toggle('active', btn.dataset.app === state.activeApp);
        });
    }

    requestAnimationFrame(loop);
});
