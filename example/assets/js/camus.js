(function () {
    "use strict";

    // 当前主题名由模板写入 <html data-camus-theme>（旧模板写在 <body> 上），运行时自动读取。
    // 读取 <html> 是为了支持脚本在 <head> 中加载：此时 body 尚未解析。
    var docEl = document.documentElement;
    var body = document.body;
    window.CAMUS_THEME =
        (docEl && docEl.getAttribute("data-camus-theme")) ||
        (body && body.getAttribute("data-camus-theme")) ||
        "";

    // tomato 主题开关：enabled=false 时直接隐藏对应按钮；
    // reverse / index 的 default 表示首次访问（无本地记录）时是否默认选中。
    // language.default 可为 "auto" / "en" / "zh"；"auto" 时按浏览器语言识别（zh* → 中文，其余 → 英文）。
    window.CAMUS_TOMATO = {
        volume: { enabled: true },
        month: { enabled: true },
        tag: { enabled: true },
        language: { enabled: true, default: "auto" },
        reverse: { enabled: true, default: false },
        index: { enabled: true, default: false },
        // persistent=true：桌面端目录常驻，可折叠并记忆状态；
        // persistent=false：隐藏折叠按钮，改由右侧目录按钮以模糊遮罩抽屉展开；
        // defaultVisible 仅在 persistent=true 时生效，表示首次访问是否显示目录。
        sidebar: { persistent: false, defaultVisible: true },
        // selection.blocked=true 时屏蔽用户选中文本（user-select: none）；
        // 开启后正文无法选中，复制时追加标题与链接的功能也随之失效。
        selection: { blocked: false },
        font: {
            family: '"Noto Serif SC", "Source Han Serif SC", "Songti SC", STSong, Georgia, "Times New Roman", serif',
            size: 15
        }
    };

    // 主题级功能开关与参数：所有主题共用，主题脚本按需读取；缺失时使用脚本内置默认值。
    window.CAMUS_THEME_SETTINGS = {
        // ── 朗读（TTS）───────────────────────────────────────────────────
        // 基于 SpeechSynthesisUtterance 逐段朗读正文，朗读时高亮当前段落并同步页面滚动；
        // 点击按钮开始朗读，再次点击暂停，继续点击恢复，读完自动停止。
        TTS: {
            // 总开关：false 时不显示朗读按钮。
            enabled: true,
            // 语速：0.1 – 10，默认 1.5（约 1.5 倍速）。
            rate: 1.5,
            // 音调：0 – 2，默认 1。
            pitch: 1,
            // 音量：0 – 1，默认 1。
            volume: 1,
            // 音色名称（voice.name），留空表示使用系统默认音色；
            // 配置的音色在当前系统不可用时自动回退到默认音色（页面语言匹配的本地音色优先）。
            // 可用音色随系统 / 浏览器而变，常用示例：
            //   macOS（Safari / Chrome）：Alex、Ava、Allison、Evan、Fred、Fiona、Karen、Moira、
            //     Rishi、Samantha、Shelley、Tessa、Victoria、Ting-Ting（中文-普通话）、
            //     Sin-ji（中文-香港）、Meijia（中文-台湾）、Li-mu、Yu-shu、
            //     Google 普通话（中国大陆）等；
            //   Windows（Edge / Chrome）：Microsoft Huihui Desktop - Chinese (Simplified, PRC)、
            //     Microsoft Yaoyao Desktop - Chinese (Simplified, PRC)、
            //     Microsoft Kangkang Desktop - Chinese (Simplified, PRC)、
            //     Microsoft Yunxi Desktop - Chinese (Simplified, PRC)、
            //     Microsoft Zira Desktop - English (United States)、
            //     Microsoft David Desktop - English (United States)、
            //     Microsoft Jenny Desktop、Microsoft Aria Desktop、Google US English 等。
            //   可在浏览器控制台执行 speechSynthesis.getVoices() 查看当前系统可用音色。
            voice: "",
            // 语言：留空表示跟随页面 <html lang>；可显式指定，如 "zh-CN"、"en-US"。
            lang: "",
            // 是否跳过代码块（<pre>）：true 时只朗读正文文字，不朗读代码。
            skipCode: true
        },
        // ── 复制 ─────────────────────────────────────────────────────────
        // 用户复制正文时，在选中文本之后自动追加「页面标题」与「原文链接」。
        copy: {
            // 总开关：false 时保持浏览器默认复制行为。
            enabled: true,
            // 是否追加页面标题（document.title）。
            appendTitle: true,
            // 是否追加原文链接（页面 <link rel="canonical">，缺省时用当前地址）。
            appendUrl: true
        }
    };

    // 除 default 外的主题在启用 html.pwa（模板输出 manifest）时注册 PWA Service Worker；
    // 从当前脚本路径推导站点根或 path_prefix。
    var pwaManifest = document.querySelector ? document.querySelector('link[rel="manifest"]') : null;
    if (pwaManifest && window.CAMUS_THEME && window.CAMUS_THEME !== "default" &&
        "serviceWorker" in navigator) {
        var script = document.currentScript;
        var scriptUrl = script && script.src ? script.src : "";
        var marker = "/js/camus.js";
        var markerIndex = scriptUrl.indexOf(marker);
        var root = markerIndex >= 0 ? scriptUrl.slice(0, markerIndex) : "";

        window.addEventListener("load", function () {
            navigator.serviceWorker.register(root + "/sw.js").catch(function () {
            });
        });
    }
})();
