(function () {
    "use strict";

    // ── tomato 主题首屏引导 ────────────────────────────────────────────────
    // 本脚本在 <head> 中同步执行，先于首帧渲染完成状态初始化，消除两类跳变：
    //   1. 目录布局：服务端渲染的页面默认「常驻目录」，脚本加载后再切换为抽屉 /
    //      折叠模式时，侧边栏与正文会先就位再滑过去（视觉上跳一下）；
    //   2. 界面语言：服务端渲染为英文，脚本按配置 / 浏览器语言切成中文时，
    //      首帧会先出现英文文案，随后整页切换。
    //
    // 职责：
    //   - 持有 i18n 词表并暴露 window.CAMUS_I18N（正文脚本与其它脚本共用）；
    //   - 解析主题模式、字号、语言与目录布局（localStorage → 配置 → 浏览器）；
    //   - 在首帧渲染前把上述状态写入 <html>（属性、布局类、文档标题）；
    //   - 打上 tm-boot 标记：待翻译文案在正文脚本完成翻译前保持隐藏，
    //     由 assets/js/tomato.js 完成翻译后移除。
    //
    // 依赖：必须在本脚本之前加载 assets/js/camus.js（提供 window.CAMUS_TOMATO 配置）。

    var root = document.documentElement;

    var THEME_KEY = "tomato-theme";
    var LANG_KEY = "tomato-lang";
    var FONT_KEY = "tomato-font-size";
    var SIDEBAR_KEY = "tomato-sidebar-collapsed";
    var FONT_MIN = 14;
    var FONT_MAX = 40;

    var I18N = {
        en: {
            "page.home": "Home",
            "page.stats": "Stats",
            "page.friends": "Friends",
            "page.search": "Search",
            "menu.toggle": "Toggle chapter list",
            "toc.toggle": "Toggle contents",
            "toc.button": "TOC",
            "toc.close": "Close contents",
            "home.back": "Back to home",
            "toc.title": "Contents",
            "filter.volume": "Volumes",
            "filter.month": "Time",
            "filter.tag": "Tags",
            "filter.button": "Filter",
            "filter.clear": "Clear filters",
            "action.reverse": "Reverse",
            "action.index": "Index",
            "action.search": "Search",
            "nav.chapters": "Chapters",
            "footer.home": "Home",
            "footer.stats": "Stats",
            "footer.friends": "Friends",
            "footer.search": "Search",
            "tools.aria": "Reading settings",
            "theme.title": "Switch theme (auto / light / dark)",
            "theme.auto": "Auto",
            "theme.light": "Light",
            "theme.dark": "Dark",
            "lang.title": "Switch language",
            "lang.label": "EN",
            "lang.auto": "Auto",
            "font.increase": "Increase font size",
            "font.decrease": "Decrease font size",
            "font.size": "Font size",
            "meta.wordsUnit": "words",
            "meta.showTime": "Show time",
            "meta.readLess": "less than 1 min",
            "meta.readApprox": "~{n} min",
            "copy.link": "Copy link",
            "copy.copied": "Copied",
            "copy.failed": "Copy failed",
            "tts.read": "Read aloud",
            "tts.pause": "Pause",
            "tts.resume": "Resume",
            "tts.title": "Read this article aloud",
            "pager.prev": "Previous",
            "pager.next": "Next",
            "pager.aria": "Chapter navigation",
            "menu.allVolumes": "All volumes",
            "menu.noVolume": "No volume",
            "menu.allTime": "All time",
            "menu.allTags": "All tags",
            "stats.totalWords": "Total words",
            "stats.articles": "Articles",
            "stats.days": "Days",
            "stats.readTime": "Total reading time",
            "unit.days": "days",
            "unit.minutes": "min",
            "stats.trend": "Trend",
            "stats.modeMonth": "Monthly",
            "stats.modeYear": "Yearly",
            "stats.switchModeAria": "Switch time range",
            "stats.yearAria": "Select year",
            "stats.metricArticles": "Articles",
            "stats.metricWords": "Words",
            "stats.switchAria": "Switch metric",
            "stats.chartAria": "Trend line chart",
            "stats.chartAriaMonthly": "Monthly article trend line chart",
            "stats.chartAriaYearly": "Yearly article trend line chart",
            "stats.noData": "No data",
            "stats.distribution": "Yearly distribution",
            "stats.tags": "Tag statistics",
            "table.year": "Year",
            "table.count": "Count",
            "table.words": "Words",
            "table.share": "Share",
            "table.tag": "Tag",
            "chart.monthAxis": "{m}",
            "chart.tooltipArticles": "{year}: {n} articles",
            "chart.tooltipWords": "{year}: {n} words",
            "chart.tooltipMonthArticles": "{year}-{month}: {n} articles",
            "chart.tooltipMonthWords": "{year}-{month}: {n} words",
            "search.heading": "Search",
            "search.placeholder": "Enter keywords",
            "search.regex": "Use regular expression",
            "search.start": "Enter keywords to search",
            "search.noResults": "No results",
            "search.indexMissing": "Search index URL is missing",
            "search.loading": "加载中",
            "search.loadFailed": "Failed to load search index: {msg}",
            "search.found": "Found {n} results",
            "search.foundLimited": "Found {n} results, showing first {m}",
            "search.invalidRegex": "Please enter a valid regular expression",
            "search.regexError": "Invalid regular expression: {msg}"
        },
        zh: {
            "page.home": "首页",
            "page.stats": "统计",
            "page.friends": "友链",
            "page.search": "搜索",
            "menu.toggle": "切换章节目录",
            "toc.toggle": "切换目录",
            "toc.button": "目录",
            "toc.close": "关闭目录",
            "home.back": "返回首页",
            "toc.title": "目录",
            "filter.volume": "分卷",
            "filter.month": "时间",
            "filter.tag": "标签",
            "filter.button": "筛选",
            "filter.clear": "清除筛选",
            "action.reverse": "倒序",
            "action.index": "序号",
            "action.search": "搜索",
            "nav.chapters": "章节列表",
            "footer.home": "首页",
            "footer.stats": "统计",
            "footer.friends": "友链",
            "footer.search": "搜索",
            "tools.aria": "阅读设置",
            "theme.title": "切换主题（自动 / 白天 / 夜间）",
            "theme.auto": "自动",
            "theme.light": "白天",
            "theme.dark": "夜间",
            "lang.title": "切换语言",
            "lang.label": "中",
            "lang.auto": "自动",
            "font.increase": "增大字号",
            "font.decrease": "减小字号",
            "font.size": "字号",
            "meta.wordsUnit": "字",
            "meta.showTime": "显示时间",
            "meta.readLess": "小于1分钟",
            "meta.readApprox": "约 {n} 分钟",
            "copy.link": "复制链接",
            "copy.copied": "已复制",
            "copy.failed": "复制失败",
            "tts.read": "朗读",
            "tts.pause": "暂停",
            "tts.resume": "继续",
            "tts.title": "朗读本文",
            "pager.prev": "上一章",
            "pager.next": "下一章",
            "pager.aria": "章节导航",
            "menu.allVolumes": "全部分卷",
            "menu.noVolume": "无分卷",
            "menu.allTime": "全部时间",
            "menu.allTags": "全部标签",
            "stats.totalWords": "总字数",
            "stats.articles": "章节数",
            "stats.days": "总创作天数",
            "stats.readTime": "总阅读时长",
            "unit.days": "天",
            "unit.minutes": "分钟",
            "stats.trend": "趋势",
            "stats.modeMonth": "月度",
            "stats.modeYear": "年度",
            "stats.switchModeAria": "切换时间范围",
            "stats.yearAria": "选择年份",
            "stats.metricArticles": "章节数量",
            "stats.metricWords": "文字数量",
            "stats.switchAria": "切换统计指标",
            "stats.chartAria": "趋势折线图",
            "stats.chartAriaMonthly": "月度章节数折线图",
            "stats.chartAriaYearly": "年度章节数折线图",
            "stats.noData": "暂无数据",
            "stats.distribution": "年度分布",
            "stats.tags": "标签统计",
            "table.year": "年份",
            "table.count": "篇数",
            "table.words": "字数",
            "table.share": "占比",
            "table.tag": "标签",
            "chart.monthAxis": "{m}月",
            "chart.tooltipArticles": "{year} 年：{n} 篇",
            "chart.tooltipWords": "{year} 年：{n} 字",
            "chart.tooltipMonthArticles": "{year} 年 {month} 月：{n} 篇",
            "chart.tooltipMonthWords": "{year} 年 {month} 月：{n} 字",
            "search.heading": "搜索",
            "search.placeholder": "输入关键词",
            "search.regex": "使用正则表达式",
            "search.start": "输入关键词开始搜索",
            "search.noResults": "暂无搜索结果",
            "search.indexMissing": "搜索索引地址缺失",
            "search.loading": "加载中",
            "search.loadFailed": "搜索索引加载失败：{msg}",
            "search.found": "找到 {n} 条",
            "search.foundLimited": "找到 {n} 条，仅显示前 {m} 条",
            "search.invalidRegex": "请输入有效的正则表达式",
            "search.regexError": "正则表达式无效：{msg}"
        }
    };

    function translate(key, vars) {
        var table = I18N[currentLanguage] || I18N.en;
        var text = table[key];
        if (typeof text !== "string") {
            text = I18N.en[key];
        }
        if (typeof text !== "string") {
            return key;
        }
        if (vars) {
            Object.keys(vars).forEach(function (name) {
                text = text.replace(new RegExp("\\{" + name + "\\}", "g"), String(vars[name]));
            });
        }
        return text;
    }

    function read(key) {
        try {
            return window.localStorage.getItem(key);
        } catch (e) {
            return null;
        }
    }

    // ── 主题配置（camus.js 提供 window.CAMUS_TOMATO）─────────────────────
    var tomatoOptions = window.CAMUS_THEME === "tomato" ? window.CAMUS_TOMATO : null;
    var tomatoFont = tomatoOptions && tomatoOptions.font ? tomatoOptions.font : {};
    var configuredFontSize = parseInt(tomatoFont.size, 10);
    var FONT_DEFAULT = isNaN(configuredFontSize)
        ? 14
        : Math.min(FONT_MAX, Math.max(FONT_MIN, Math.round(configuredFontSize)));

    function clampFont(value) {
        if (isNaN(value)) {
            return FONT_DEFAULT;
        }
        return Math.min(FONT_MAX, Math.max(FONT_MIN, Math.round(value)));
    }

    // ── 字号与字体：首帧前写入 CSS 变量，避免正文加载后重新排版 ──────────
    if (typeof tomatoFont.family === "string" && tomatoFont.family.trim() !== "") {
        root.style.setProperty("--tm-font-family", tomatoFont.family);
    }
    var storedFont = parseInt(read(FONT_KEY), 10);
    root.style.setProperty(
        "--tm-font-size",
        clampFont(isNaN(storedFont) ? FONT_DEFAULT : storedFont) + "px"
    );

    // ── 主题模式（自动 / 白天 / 夜间）──────────────────────────────────
    var themeMedia = window.matchMedia
        ? window.matchMedia("(prefers-color-scheme: dark)")
        : { matches: false };
    var storedTheme = read(THEME_KEY);
    var themeMode = storedTheme === "dark" || storedTheme === "light" || storedTheme === "auto"
        ? storedTheme
        : "auto";
    root.setAttribute("data-theme", themeMode === "auto" ? (themeMedia.matches ? "dark" : "light") : themeMode);
    root.setAttribute("data-theme-mode", themeMode);

    // ── 语言 ────────────────────────────────────────────────────────────
    var languageOptions = tomatoOptions && tomatoOptions.language ? tomatoOptions.language : {};
    var languageEnabled = languageOptions.enabled !== false;
    var defaultLanguageMode =
        languageOptions.default === "zh" || languageOptions.default === "en" || languageOptions.default === "auto"
            ? languageOptions.default
            : "auto";

    function detectBrowserLanguage() {
        var nav = window.navigator || {};
        var langs = Array.isArray(nav.languages) && nav.languages.length ? nav.languages : [nav.language || nav.userLanguage || "en"];
        var primary = String(langs[0] || "en").toLowerCase();
        return primary.indexOf("zh") === 0 ? "zh" : "en";
    }

    function resolveLanguage(mode) {
        return mode === "auto" ? detectBrowserLanguage() : mode;
    }

    var storedLanguage = read(LANG_KEY);
    var currentLanguageMode =
        storedLanguage === "zh" || storedLanguage === "en" || storedLanguage === "auto" ? storedLanguage : defaultLanguageMode;
    var currentLanguage = resolveLanguage(currentLanguageMode);

    root.setAttribute("lang", currentLanguage === "zh" ? "zh-CN" : "en");
    root.setAttribute("data-lang-mode", currentLanguageMode);

    // 翻译接口：正文脚本（tomato.js）与共享脚本（reader.js / search.js）共用。
    window.CAMUS_I18N = {
        current: function () {
            return currentLanguage;
        },
        mode: function () {
            return currentLanguageMode;
        },
        enabled: function () {
            return languageEnabled;
        },
        t: translate,
        setMode: function (mode) {
            currentLanguageMode = mode === "zh" || mode === "en" ? mode : "auto";
            currentLanguage = resolveLanguage(currentLanguageMode);
        },
        // 正文脚本完成翻译后置为 true（供首屏兜底逻辑判断）。
        ready: false
    };

    // ── 目录布局：常驻（可折叠）或抽屉，首帧前定好，避免侧边栏滑出 ──────
    var sidebarOptions = tomatoOptions && tomatoOptions.sidebar ? tomatoOptions.sidebar : {};
    var sidebarPersistent = sidebarOptions.persistent !== false;
    var sidebarDefaultVisible = sidebarOptions.defaultVisible !== false;

    if (sidebarPersistent) {
        var storedSidebar = read(SIDEBAR_KEY);
        var collapsed = storedSidebar === "1" || (storedSidebar !== "0" && !sidebarDefaultVisible);
        root.classList.toggle("tm-collapsed", collapsed);
    } else {
        root.classList.add("tm-drawer-mode");
    }

    // ── 文档标题：与服务端渲染保持同一语言，避免标签页标题中途切换 ──────
    var page = root.getAttribute("data-page") || "";
    var siteTitle = root.getAttribute("data-site-title") || "";
    if (page && siteTitle) {
        document.title = translate("page." + page) + " | " + siteTitle;
    }

    // ── 首帧标记：待翻译文案在正文脚本完成翻译前保持隐藏 ────────────────
    root.classList.add("tm-boot");
    window.setTimeout(function () {
        // 正文脚本未执行（加载失败等）时解除隐藏，避免文案长期不可见。
        if (!window.CAMUS_I18N.ready) {
            root.classList.remove("tm-boot");
        }
    }, 3000);
})();
