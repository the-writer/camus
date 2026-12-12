(function () {
    "use strict";

    // ==========================================================================
    // 共享阅读脚本（tomato / pixel 主题共用）
    //   复制正文时，在选中文本后自动追加「页面标题 + 原文链接」
    //
    // 配置来源：camus.js 的 window.CAMUS_THEME_SETTINGS；
    // 配置缺失时使用本脚本内置默认值。
    // ==========================================================================

    // ── 配置 ──────────────────────────────────────────────────────────────
    var settings = window.CAMUS_THEME_SETTINGS || {};
    var copyOptions = settings.copy || {};

    // ── 工具 ──────────────────────────────────────────────────────────────
    function escapeHtml(text) {
        return String(text || "")
            .replace(/&/g, "&amp;")
            .replace(/</g, "&lt;")
            .replace(/>/g, "&gt;")
            .replace(/"/g, "&quot;");
    }

    // ==========================================================================
    // 复制时追加页面标题与原文链接
    // ==========================================================================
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

    initCopy();
})();
