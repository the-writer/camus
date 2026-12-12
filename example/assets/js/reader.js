(function () {
    "use strict";

    // ==========================================================================
    // 共享阅读脚本（tomato / pixel 主题共用）
    //   1. 复制正文时，在选中文本后自动追加「页面标题 + 原文链接」
    //   2. 朗读（TTS）：SpeechSynthesisUtterance 逐段朗读，高亮当前段并同步页面滚动
    //   3. 屏蔽用户选中（window.CAMUS_TOMATO.selection.blocked）
    //
    // 配置来源：camus.js 的 window.CAMUS_THEME_SETTINGS / window.CAMUS_TOMATO；
    // 配置缺失时使用本脚本内置默认值。
    // ==========================================================================

    // ── 常量 ──────────────────────────────────────────────────────────────
    // 朗读高亮的类名（样式由本脚本注入，主题可覆盖同名 CSS 变量）
    var HIGHLIGHT_CLASS = "camus-tts-current";
    // 注入样式的元素 ID
    var STYLE_ID = "camus-reader-style";
    // 屏蔽选中样式的元素 ID
    var LOCK_STYLE_ID = "camus-selection-lock";
    // 视作「行」的块级标签：逐个朗读并高亮
    var BLOCK_TAGS = {
        P: true, H1: true, H2: true, H3: true, H4: true, H5: true, H6: true,
        LI: true, PRE: true, BLOCKQUOTE: true, FIGCAPTION: true,
        DT: true, DD: true, TD: true, TH: true, CAPTION: true
    };
    // 朗读按钮的标记属性
    var TOGGLE_ATTR = "data-tts-toggle";
    // 朗读内容的标记属性
    var CONTENT_ATTR = "data-tts-content";

    // 朗读相关文案（主题提供 i18n 时优先使用主题文案）
    var I18N = {
        en: {
            "tts.read": "Read aloud",
            "tts.pause": "Pause",
            "tts.resume": "Resume",
            "tts.title": "Read this article aloud",
            "tts.unsupported": "Speech synthesis is not supported by this browser",
            "tts.empty": "No readable content on this page"
        },
        zh: {
            "tts.read": "朗读",
            "tts.pause": "暂停",
            "tts.resume": "继续",
            "tts.title": "朗读本文",
            "tts.unsupported": "当前浏览器不支持朗读",
            "tts.empty": "本页没有可朗读的内容"
        }
    };

    // 注入样式：颜色、圆角等集中在 CSS 自定义属性中，主题可覆盖。
    var STYLE_TEXT = `
:root {
    --camus-tts-highlight-bg: rgba(255, 196, 0, 0.16);
    --camus-tts-highlight-border: rgba(255, 196, 0, 0.45);
    --camus-tts-highlight-radius: 3px;
}
.${HIGHLIGHT_CLASS} {
    background-color: var(--camus-tts-highlight-bg);
    box-shadow: 0 0 0 2px var(--camus-tts-highlight-border);
    border-radius: var(--camus-tts-highlight-radius);
    transition: background-color 0.2s ease, box-shadow 0.2s ease;
}
`;

    // ── 工具 ──────────────────────────────────────────────────────────────
    function clampNumber(value, min, max, fallback) {
        var num = typeof value === "number" ? value : parseFloat(value);
        if (!isFinite(num)) {
            return fallback;
        }
        return Math.min(max, Math.max(min, num));
    }

    function detectLanguage() {
        var lang = (document.documentElement && document.documentElement.getAttribute("lang")) || "";
        return lang.toLowerCase().indexOf("zh") === 0 ? "zh" : "en";
    }

    // 翻译：优先使用主题提供的 window.CAMUS_I18N，缺失时回退本脚本内置文案。
    function translate(key) {
        var api = window.CAMUS_I18N;
        if (api && typeof api.t === "function") {
            var text = api.t(key);
            if (typeof text === "string" && text !== key) {
                return text;
            }
        }
        var table = I18N[detectLanguage()] || I18N.en;
        return table[key] || key;
    }

    function escapeHtml(text) {
        return String(text || "")
            .replace(/&/g, "&amp;")
            .replace(/</g, "&lt;")
            .replace(/>/g, "&gt;")
            .replace(/"/g, "&quot;");
    }

    function injectStyle(id, text) {
        if (document.getElementById(id)) {
            return;
        }
        var style = document.createElement("style");
        style.id = id;
        style.textContent = text;
        (document.head || document.documentElement).appendChild(style);
    }

    // ==========================================================================
    // 1. 复制时追加页面标题与原文链接
    // ==========================================================================
    var settings = window.CAMUS_THEME_SETTINGS || {};
    var copyOptions = settings.copy || {};

    // 原文链接：优先使用页面声明的 canonical 地址，缺省时使用当前地址。
    function pageUrl() {
        var link = document.querySelector('link[rel="canonical"]');
        if (link) {
            var href = link.getAttribute("href");
            if (href) {
                try {
                    return new URL(href, window.location.href).href;
                } catch (e) {
                    /* 地址不合法时回退当前地址 */
                }
            }
        }
        return window.location.href;
    }

    // 追加内容：标题与链接各占一行，与选中文本之间空一行。
    function copySuffix() {
        var lines = [];
        if (copyOptions.appendTitle !== false) {
            var title = (document.title || "").trim();
            if (title) {
                lines.push(title);
            }
        }
        if (copyOptions.appendUrl !== false) {
            lines.push(pageUrl());
        }
        if (!lines.length) {
            return "";
        }
        return "\n\n" + lines.join("\n");
    }

    // 把追加内容插入 HTML 片段尾部（优先插到 </body> 之前）。
    function appendHtml(html, suffix) {
        if (!html) {
            return html;
        }
        var lower = html.toLowerCase();
        var bodyEnd = lower.lastIndexOf("</body>");
        if (bodyEnd >= 0) {
            return html.slice(0, bodyEnd) + suffix + html.slice(bodyEnd);
        }
        var htmlEnd = lower.lastIndexOf("</html>");
        if (htmlEnd >= 0) {
            return html.slice(0, htmlEnd) + suffix + html.slice(htmlEnd);
        }
        return html + suffix;
    }

    function initCopy() {
        if (copyOptions.enabled === false) {
            return;
        }

        document.addEventListener("copy", function (event) {
            var data = event.clipboardData;
            if (!data) {
                return;
            }

            var selection = window.getSelection ? window.getSelection() : null;
            var text = selection ? String(selection.toString()) : "";
            if (!text.trim()) {
                return;
            }

            var suffix = copySuffix();
            if (!suffix) {
                return;
            }

            event.preventDefault();
            data.setData("text/plain", text + suffix);

            var html = data.getData("text/html");
            if (html) {
                var block = "<p>" + escapeHtml(suffix.replace(/^\n\n/, "").replace(/\n/g, "<br />")) + "</p>";
                data.setData("text/html", appendHtml(html, block));
            }
        });
    }

    // ==========================================================================
    // 2. 朗读（TTS）
    // ==========================================================================
    var ttsOptions = settings.TTS || {};

    var TTS_ENABLED = ttsOptions.enabled !== false;
    var TTS_RATE = clampNumber(ttsOptions.rate, 0.1, 10, 1.5);
    var TTS_PITCH = clampNumber(ttsOptions.pitch, 0, 2, 1);
    var TTS_VOLUME = clampNumber(ttsOptions.volume, 0, 1, 1);
    var TTS_VOICE = typeof ttsOptions.voice === "string" ? ttsOptions.voice.trim() : "";
    var TTS_LANG = typeof ttsOptions.lang === "string" ? ttsOptions.lang.trim() : "";
    var TTS_SKIP_CODE = ttsOptions.skipCode !== false;

    var synth = window.speechSynthesis || null;
    var segments = [];
    var segmentIndex = -1;
    var pendingIndex = -1;
    var playing = false;
    var paused = false;
    var generation = 0;
    var utterance = null;
    var activeElement = null;
    var voiceCache = null;
    var button = null;

    // 可用音色：配置音色不可用时回退到默认音色（页面语言匹配的本地音色优先）。
    function resolveVoice() {
        if (!synth) {
            return null;
        }
        var voices = synth.getVoices();
        if (!voices || !voices.length) {
            return null;
        }
        if (voiceCache) {
            return voiceCache;
        }

        var found = null;
        if (TTS_VOICE) {
            var lower = TTS_VOICE.toLowerCase();
            for (var i = 0; i < voices.length && !found; i++) {
                if (voices[i].name === TTS_VOICE) {
                    found = voices[i];
                }
            }
            for (var j = 0; j < voices.length && !found; j++) {
                var name = (voices[j].name || "").toLowerCase();
                if (name === lower || name.indexOf(lower) >= 0) {
                    found = voices[j];
                }
            }
        }

        if (!found) {
            var lang = (TTS_LANG || (document.documentElement && document.documentElement.getAttribute("lang")) ||
                navigator.language || "").toLowerCase();
            var prefix = lang.split(/[-_]/)[0];
            var matched = [];
            for (var k = 0; k < voices.length; k++) {
                if ((voices[k].lang || "").toLowerCase().indexOf(prefix) === 0) {
                    matched.push(voices[k]);
                }
            }
            for (var m = 0; m < matched.length && !found; m++) {
                if (matched[m].localService) {
                    found = matched[m];
                }
            }
            if (!found) {
                found = matched[0] || voices[0];
            }
        }

        voiceCache = found;
        return voiceCache;
    }

    function isBlock(el) {
        return BLOCK_TAGS[el.tagName] === true;
    }

    function hasBlockChild(el) {
        for (var child = el.firstElementChild; child; child = child.nextElementSibling) {
            if (isBlock(child)) {
                return true;
            }
        }
        return false;
    }

    function normalizeText(text) {
        return String(text || "").replace(/\s+/g, " ").trim();
    }

    // 逐块收集正文：块内不再包含块级子元素时，整块作为一段。
    function collectSegments(root) {
        var result = [];

        function push(el) {
            var text = normalizeText(el.textContent);
            if (text) {
                result.push({ el: el, text: text });
            }
        }

        function visit(node) {
            for (var child = node.firstElementChild; child; child = child.nextElementSibling) {
                if (child.tagName === "SCRIPT" || child.tagName === "STYLE") {
                    continue;
                }
                if (isBlock(child)) {
                    if (child.tagName === "PRE" && TTS_SKIP_CODE) {
                        continue;
                    }
                    if (hasBlockChild(child)) {
                        visit(child);
                    } else {
                        push(child);
                    }
                } else {
                    visit(child);
                }
            }
        }

        visit(root);
        return result;
    }

    function findContent() {
        var marked = document.querySelector("[" + CONTENT_ATTR + "]");
        if (marked) {
            return marked;
        }
        return document.querySelector(".tm-content, .chapter-content");
    }

    function findButton() {
        return document.querySelector("[" + TOGGLE_ATTR + "]");
    }

    function highlight(el) {
        if (activeElement && activeElement !== el) {
            activeElement.classList.remove(HIGHLIGHT_CLASS);
        }
        activeElement = el || null;
        if (el) {
            el.classList.add(HIGHLIGHT_CLASS);
        }
    }

    // 同步页面滚动：把当前朗读的段落滚动到视口中部。
    function scrollToSegment(el) {
        if (!el || typeof el.scrollIntoView !== "function") {
            return;
        }
        try {
            el.scrollIntoView({ behavior: "smooth", block: "center" });
        } catch (e) {
            el.scrollIntoView();
        }
    }

    function updateButton() {
        if (!button) {
            return;
        }
        var label = playing ? (paused ? translate("tts.resume") : translate("tts.pause")) : translate("tts.read");
        button.textContent = label;
        button.setAttribute("data-state", playing ? (paused ? "paused" : "playing") : "idle");
        button.setAttribute("aria-pressed", playing ? "true" : "false");
        var title = translate("tts.title");
        button.setAttribute("title", title);
        button.setAttribute("aria-label", title);
    }

    function speakSegment(index) {
        if (index < 0 || index >= segments.length) {
            stop();
            return;
        }

        var segment = segments[index];
        segmentIndex = index;

        highlight(segment.el);
        scrollToSegment(segment.el);

        var current = new SpeechSynthesisUtterance(segment.text);
        current.rate = TTS_RATE;
        current.pitch = TTS_PITCH;
        current.volume = TTS_VOLUME;

        var voice = resolveVoice();
        if (voice) {
            current.voice = voice;
        }
        var lang = TTS_LANG || (document.documentElement && document.documentElement.getAttribute("lang")) || "";
        if (lang) {
            current.lang = lang;
        }

        var token = generation;
        current.onend = function () {
            if (token !== generation) {
                return;
            }
            if (paused) {
                pendingIndex = index + 1;
                return;
            }
            speakSegment(index + 1);
        };
        current.onerror = function (event) {
            if (token !== generation) {
                return;
            }
            var reason = event && event.error ? event.error : "";
            if (reason === "canceled" || reason === "interrupted") {
                return;
            }
            stop();
        };

        utterance = current;
        synth.speak(current);
    }

    function start() {
        if (!synth) {
            return;
        }
        if (!segments.length) {
            if (button) {
                button.setAttribute("title", translate("tts.empty"));
            }
            return;
        }

        generation += 1;
        synth.cancel();
        pendingIndex = -1;
        segmentIndex = -1;
        playing = true;
        paused = false;
        speakSegment(0);
        updateButton();
    }

    function pause() {
        if (!playing || paused) {
            return;
        }
        synth.pause();
        paused = true;
        updateButton();
    }

    function resume() {
        if (!playing || !paused) {
            return;
        }
        paused = false;
        if (pendingIndex >= 0) {
            var index = pendingIndex;
            pendingIndex = -1;
            speakSegment(index);
        } else {
            synth.resume();
        }
        updateButton();
    }

    function stop() {
        generation += 1;
        playing = false;
        paused = false;
        pendingIndex = -1;
        segmentIndex = -1;
        utterance = null;
        if (synth) {
            synth.cancel();
        }
        highlight(null);
        updateButton();
    }

    function toggle() {
        if (!playing) {
            start();
            return;
        }
        if (paused) {
            resume();
            return;
        }
        pause();
    }

    function initTTS() {
        button = findButton();
        if (!button) {
            return;
        }

        if (!TTS_ENABLED) {
            button.hidden = true;
            return;
        }

        injectStyle(STYLE_ID, STYLE_TEXT);

        if (!synth || typeof window.SpeechSynthesisUtterance !== "function") {
            button.disabled = true;
            button.textContent = translate("tts.read");
            button.setAttribute("title", translate("tts.unsupported"));
            button.setAttribute("aria-label", translate("tts.unsupported"));
            return;
        }

        var content = findContent();
        if (content) {
            segments = collectSegments(content);
        }

        button.addEventListener("click", toggle);
        updateButton();

        // 音色列表异步加载：加载完成后重新解析音色。
        if (typeof synth.addEventListener === "function") {
            synth.addEventListener("voiceschanged", function () {
                voiceCache = null;
            });
        }

        // 主题切换语言后同步按钮文案。
        document.addEventListener("tomato-lang-change", function () {
            updateButton();
        });
    }

    // ==========================================================================
    // 3. 屏蔽用户选中
    // ==========================================================================
    function initSelectionLock() {
        var tomato = window.CAMUS_TOMATO || {};
        var selection = tomato.selection || {};
        if (selection.blocked !== true) {
            return;
        }

        injectStyle(LOCK_STYLE_ID, `
html, body {
    -webkit-user-select: none;
    user-select: none;
}
input, textarea, [contenteditable="true"] {
    -webkit-user-select: text;
    user-select: text;
}
`);
    }

    initCopy();
    initTTS();
    initSelectionLock();
})();
