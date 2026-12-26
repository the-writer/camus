# 5. 模板与渲染

实现：`common/common/render/render.cpp`、`camus/src/writer.cpp`、`camus/src/yaml_config.cpp`。

## 5.1 主题解析

主题由多个模板组成，类型枚举 `camus_theme_type`（`yaml_config.h`）：

| 类型 | 文件 | 用途 |
|---|---|---|
| `CAMUS_THEME_TYPE_HOME` | `home.html` | 目录索引页 |
| `CAMUS_THEME_TYPE_PAGE` | `page.html` | 文章页 |
| `CAMUS_THEME_TYPE_STATS` | `stats.html` | 统计页 |
| `CAMUS_THEME_TYPE_FRIENDS` | `friends.html` | 友链页 |
| `CAMUS_THEME_TYPE_SEARCH` | `search.html` | 搜索页（可选；仅 tomato / pixel 提供） |
| `CAMUS_THEME_TYPE_NOT_FOUND` | `404.html` | 404 页面（可选；内置 5 个主题均提供） |

`404.html` 为可选主题类型：主题目录存在该文件时在输出根目录渲染 `404.html`（使用配置 JSON `conf_.json()` 作为模板数据，包含 `site` / `render` / `path_prefix` / `build` 等），缺失时跳过（不会 fatal）；各内置主题的 404 页面保持简洁并沿用对应主题的配色与排版，包含 `404`、未找到提示与返回首页链接（`{{ with_prefix("/") }}`）。

`search.html` 为可选主题类型：主题目录存在该文件时才生成搜索页与索引，缺失时跳过（不会 fatal）。构建时若有搜索页，会把所有 `visibility != hidden` 的文章打包为文件名不显眼的索引文件（`CAMUS_SEARCH_INDEX_NAME`，当前为 `9f3a7c1e.bin`，模板通过 `build.search_url` 注入 `window.CAMUS_SEARCH_URL`）：内容为 `标题\t链接\t时间\t标签\t正文` 的逐行文本（时间为 `YYYY-MM-DD`，标签以逗号分隔，制表符/换行已替换为空格），先 gzip 压缩再对每个字节 XOR `0x5A`，避免下载后直接按普通 gzip 解出整站文本。压缩后的字节流按 `CAMUS_SEARCH_PART_SIZE`（32KB）切分为多个分片（每片使用较长的随机 `*.bin` 文件名，不在文件名中体现序号），并以 `CAMUS_SEARCH_INDEX_NAME` 写一个 JSON manifest（含 `version` / `encoding` / `part_size` / `parts` 顺序）。运行时 `assets/js/search.js` 先读取 `window.CAMUS_SEARCH_URL` 指向的 manifest，再按 `parts` 顺序并发下载分片（并发上限 6），拼接后 XOR 还原并用 `DecompressionStream("gzip")` 解压；若响应不是 manifest（旧版单文件索引）则直接按单文件处理，按 `indexOf`（默认）或用户开启的正则表达式（`RegExp(..., "i")`）匹配标题与正文，最多渲染 100 条结果链接；每条结果第一行为标题链接，第二行显示发布时间与标签列表（`search-result-meta`），不再显示 URL。搜索关键词与正则开关会实时同步到 URL 的 `q` 与 `re=1` 查询参数（`history.replaceState`，输入为空 / 关闭正则时移除对应参数），带 `?q=关键词`、`?re=1` 的链接打开后会自动恢复输入内容与正则状态，并在索引加载完成后执行搜索。`tomato` 启用「序号」时，搜索结果标题会带上对应章节序号（`window.CAMUS_CHAPTER_INDEX`，切换序号后即时刷新）。`tomato` 的搜索结果区包在 `.tm-panel`（`.tm-search-panel`，最小高度 240px）内：输入框为空（默认）时显示「Enter keywords to search / 输入关键词开始搜索」空状态，无匹配时显示「No results / 暂无搜索结果」，文案跟随 tomato 当前语言（通过 `window.CAMUS_I18N`，切换语言后重新渲染）；始终渲染空状态而非隐藏结果区；搜索输入框字号略小（`0.9rem`），正则开关为输入框内部最右侧的图标按钮（`assets/icons/regex.svg`，通过 CSS mask 跟随文字颜色，激活时高亮）。搜索页复用完整左侧章节目录与控件，入口使用主题色 SVG 放大镜（`assets/icons/search.svg`，通过 CSS mask 跟随文字颜色）；`pixel` 的搜索页复用像素风格容器，并由 `.cover` 限定内容最大宽度 1100px（移动端按断点收窄内边距）。搜索索引加载中的状态文案在 `tomato` / `pixel` 与 `search.js` 中统一为「加载中」（静态占位与 i18n `search.loading` 均为该文案）。

加载顺序（`yaml_config.cpp:244-264`）：

1. 若本地存在 `theme/{theme_name}/{type}.html`，优先使用本地覆盖。
2. 否则查找 `.camus/theme/{theme_name}/{type}.html`（`-c --full` 复制）。
3. 仍未找到时在平台数据目录中查找同名文件（macOS `~/Library/Application Support/Camus`，Linux `/var/lib/camus`）。
4. 文件不存在时 `logging::fatal("read theme content failed ...")`，进程退出 127。

`theme_name` 默认 `default`；示例站点使用 `terminal`。HTML 引擎固定为 `default`（inja），不再从配置读取，`theme_name` 也不会再拼接引擎子路径。

所有内置主题（`default`/`document`/`pixel`/`terminal`/`tomato`）都额外引用公共资源入口：

- 样式：`{{ with_prefix("/css/style.css") }}`，对应本地 `assets/css/style.css`
- 脚本：`{{ with_prefix("/js/camus.js") }}`，对应本地 `assets/js/camus.js`

`style.css` 在默认资源中为空文件（供站点自定义公共样式）；`camus.js` 提供主题名读取、开关配置与 Service Worker 注册。用户可在本地 `./assets` 下提供同名文件覆盖，不存在时构建不会报错。

`tomato` 与 `pixel` 主题的所有页面额外引用共享阅读脚本 `{{ with_prefix("/js/reader.js") }}`（对应本地 `assets/js/reader.js`），提供「复制时追加来源」「朗读（TTS）」「屏蔽用户选中」三项能力（详见 §5.1.1）。其余主题不引用该脚本。

`camus.js` 运行时通过模板写入的 `<html data-camus-theme="{{ render.theme_name }}">` 自动读取主题名并写入 `window.CAMUS_THEME`（兼容旧模板写在 `<body>` 上的写法，优先取 `<html>` 上的属性，以便脚本在 `<head>` 中加载），同时生成 tomato 开关配置 `window.CAMUS_TOMATO`：

```js
window.CAMUS_TOMATO = {
  volume:  { enabled: true },
  month:   { enabled: true },
  tag:     { enabled: true },
  language: { enabled: true, default: "auto" },
  reverse: { enabled: true, default: false },
  index:   { enabled: true, default: false },
  sidebar: { persistent: true, defaultVisible: true },
  selection: { blocked: false },
  font: {
    family: '"Noto Serif SC", "Source Han Serif SC", "Songti SC", STSong, Georgia, "Times New Roman", serif',
    size: 14
  }
};
```

- `enabled=false` 时对应按钮直接隐藏（分卷 / 时间 / 标签 / 语言 / 倒序 / 序号均支持）。
- `language.default` 为首次访问的默认语言模式（`auto` / `en` / `zh`，默认 `auto`）：`auto` 时按浏览器语言识别（首选语言以 `zh` 开头 → 中文，其余 → 英文）；已有 `localStorage` 记录 `tomato-lang`（`auto` / `en` / `zh`）优先。语言按钮在白天 / 夜间按钮下方，图标随模式自动切换（`auto` 为地球 `language.svg`、`en` 为 `A`（`language-en.svg`）、`zh` 为 `文`（`language-zh.svg`），均通过 CSS mask 跟随文字颜色），点击按 `auto → 英文 → 中文 → auto` 循环切换并持久化，按钮文案在 `auto` 时显示 `Auto` / `自动`，否则显示当前语言 `EN` / `中`。
- `tomato-boot.js`（首屏引导脚本，见下）持有 i18n 词表并暴露 `window.CAMUS_I18N`（`current()` 返回生效语言、`mode()` 返回 `auto` / `en` / `zh` 模式、`t()` 翻译、`setMode()` 切换模式、`enabled()` 返回语言开关状态）供 `tomato.js` / `search.js` / `reader.js` 等脚本共用；`tomato.js` 通过 `data-i18n` / `data-i18n-title` / `data-i18n-aria-label` / `data-i18n-placeholder` 应用翻译；切换语言时派发 `tomato-lang-change` 事件。
- `reverse` / `index` 的 `default` 表示无本地记录时是否默认选中；已有 `localStorage` 记录优先。
- `sidebar.persistent` 为目录（侧边栏）持久显示开关：`true`（默认）时桌面端常驻目录，使用 `#tm-menu` 折叠按钮并记忆折叠状态（`tomato-sidebar-collapsed`）；`false` 时隐藏折叠按钮，改为在右侧阅读设置栏的语言按钮上方显示目录按钮（`#tm-toc`），点击后目录以抽屉形式展开，其余区域显示全屏模糊遮罩（`backdrop-filter: blur(8px)`），点击遮罩关闭目录，且不写折叠状态到本地。折叠按钮与目录按钮的显隐由样式表按 `<html>` 上的 `tm-drawer-mode` 决定（`html.tm-drawer-mode .tm-menu-btn { display: none }`、`#tm-toc { display: none }`、`html.tm-drawer-mode #tm-toc { display: flex }`），因此首帧即到位，不会先出现再消失。
- `sidebar.defaultVisible` 仅在 `sidebar.persistent=true` 时生效：表示无本地折叠记录时首次访问是否显示目录（默认 `true`）；已有 `tomato-sidebar-collapsed` 记录优先。`persistent=false` 时目录默认隐藏，由目录按钮展开。
- `font.family` / `font.size` 为正文默认字体与字号：`font.size` 会限制在 14–40px，且已有 `localStorage` 字号记录优先；`font.family` 写入 CSS 变量 `--tm-font-family`。
- `selection.blocked` 为「是否屏蔽用户选中」开关（默认 `false`，即允许选中）：`true` 时 `reader.js` 注入 `user-select: none` 样式（`html` / `body`），正文无法选中，表单控件仍可选择；该开关对 `tomato` 与 `pixel` 两个主题同时生效（由 `reader.js` 统一处理，不依赖 `tomato.js`）。
- 仅当 `window.CAMUS_THEME === "tomato"` 时 `tomato.js` 才应用这些开关；tomato 模板在 `<head>` 中按 `camus.js` → `tomato-boot.js` 的顺序加载，文末再加载 `reader.js` → `tomato.js` →（highlight.js CDN）→ `highlight-init.js`，主题脚本先于 CDN 脚本执行，避免 CDN 延迟拖慢文案翻译。

除 `default` 外的内置主题（`tomato` / `pixel` / `document` / `terminal`）支持 PWA（`html.pwa` 默认 `true`，为 `false` 时不生成）：模板 `<head>` 引入主题对应的 `manifest-<theme>.webmanifest`（构建时由 `emit_pwa()` **仅按当前主题**生成；`default` 或未知主题不生成）；`name` 为 `site.title - site.subtitle`（无副标题时仅标题，副标题中的 `<br />` 转为空格），`short_name` 取 `site.title`；图标优先取站点 `logo`（未设置回退 `cover`），未配置时所有主题共用 `imgs/pwa-icon.png`。`camus.js` 在存在 manifest 且主题非 `default` 时注册 `sw.js`（从自身脚本路径推导站点根与 `path_prefix`）。Service Worker 对页面导航采用网络优先、缓存回退，对同源静态资源采用 stale-while-revalidate。

`pixel` 主题在 `assets/css/pixel-inja.css` 中设置 `html { font-size: 85%; }`，字体与基于 rem 的元素尺寸整体约缩小 15%。`pixel` 主题的文章页字数统计行（`.chapter-meta`）末尾提供「朗读」按钮（`.chapter-meta .tts-button`），点击后由 `reader.js` 逐段朗读正文（详见 §5.1.1）。当 `build.with_remark: true` 且文章 Front Matter 的 `remark` 非空时，文章页在 `.chapter-content` 正文前以 `<blockquote class="chapter-remark-note">` 展示其渲染结果（继承引用块样式，字号 `0.85em`、行高 `1.8`、段间距 `0.5rem`、引用块及其中段落 `text-indent: 0`，样式内联在 `theme/pixel/page.html`）。`pixel` 主题的页脚链接（`build.powered_by`）在「Friends」右侧额外提供「Search」入口，其余主题不显示搜索入口；首页/目录页的 `▶ INDEX ◀` 标题行最右侧另有一个仅作展示的假搜索框（`.toc-search`，`SEARCH...` 占位，用 `<a>` 实现、不可输入），点击直接跳转 `search.html`。

`document` / `pixel` / `terminal` / `tomato` 的正文样式区分行内代码与围栏代码块：`pre` 内的 `code` 不再套用行内代码的边框、底色与内边距，代码块边框只由 `pre` 提供。四个主题均从 CDN 加载 highlight.js 进行语法高亮（`tomato` 同时覆盖首页正文），并在 `assets/js/highlight-init.js` 中把 `language-shell` 统一映射为 bash 语法后调用 `highlightAll()`，因此 `shell` / `ini` 等围栏代码会正常着色。

`tomato` 是小说阅读主题：左侧为章节目录（桌面端可点击折叠，移动端默认隐藏并以遮罩抽屉展开；目录栏宽度由 `--tm-sidebar-width` 控制，默认 `400px`，视口 `max-width: 1600px` 时收紧为 `300px`，见 `assets/css/tomato.css`），右侧为正文；目录收起 / 展开按钮（`#tm-menu`，`.tm-menu-btn`）在桌面端固定于目录右缘上方（折叠后回落到左上角），移动端（`max-width: 900px`）固定在屏幕右上角；当 `sidebar.persistent=false` 时不显示该折叠按钮，改在右侧阅读设置栏语言按钮上方显示目录按钮（`#tm-toc`，按钮文案 i18n `toc.button`，英文 `TOC` / 中文 `目录`；标题与 aria-label 为 `toc.toggle`），点击后目录以抽屉展开（桌面端宽度 `500px`）、其余区域显示全屏模糊遮罩（`backdrop-filter: blur(8px)`），点击遮罩或抽屉右上角关闭按钮（`#tm-drawer-close`，i18n `toc.close`）关闭目录；桌面端目录收起时（含 `sidebar.persistent=false` 的抽屉模式）`.tm-main` 高度为 `100vh`、`.tm-reader` 背景色为 `var(--tm-panel)`；上一章 / 下一章仅显示按钮文案，并按 `html.sort` 的顺序（默认更新时间降序、最新在前）取相邻文章（`nav.chapter_prev_*` / `nav.chapter_next_*`），与侧栏目录顺序一致。侧栏底部「友链」右侧提供「搜索」入口，目录栏「序号」右侧提供放大镜按钮，均跳转独立搜索页（`search.html`）；目录支持按分卷筛选（`分卷` 下拉，含「全部分卷」「无分卷」与各不重复分卷；下拉菜单默认宽 200px、最高 400px、右对齐且菜单项行高紧凑）、按时间筛选（`时间` 下拉，按文章 `write_time` 的 UTC 月份分组，已存在的月份显示为 `YYYY-MM`，含「全部时间」；每个时间项的右侧显示文章数量（含全部时间总数），与分卷筛选可叠加）、按标签筛选（`标签` 下拉，列出全部标签并按文章数降序、同数按名称升序，含「全部标签」；每项右侧显示文章数量，可与分卷 / 时间筛选叠加）、倒序（`倒序`）与数字序号（`序号`，右对齐，数字后带 `.`；列宽至少两位数字，并随全书章节数增长），分卷 / 时间 / 标签已选中筛选值以及倒序 / 序号启用时，按钮均使用主题色高亮，分卷标题在目录中以单独一行的小标题展示（分卷标题与「分卷」筛选下拉项均使用 `chapters[].volume` 的祖先链显示标题，二级及更深分卷显示为 `分卷名·二级分卷名[·…]`）；章节名过长时单行省略（`...`），副标题与章节名在内容被截断时，悬浮/聚焦会通过主题自绘的深色提示框（非系统原生 `title`）显示完整文本。提供字号调节（默认 `14px`，范围 `14–40px`；移动端阅读设置栏仅显示图标、不显示文字标签，字号收为一个 `Aa` 图标 `#tm-font-toggle`，点击后在图标上方显示纵向拖动条，点击图标或其它区域收起）、主题模式（自动 / 白天 / 夜间，自动模式跟随系统深浅色）与中英文切换（默认自动识别浏览器语言，语言按钮位于白天 / 夜间按钮下方），均通过 `localStorage` 持久化并在下次访问时自动恢复（键 `tomato-font-size`、`tomato-theme`（`auto` / `light` / `dark`）、`tomato-lang`（`auto` / `en` / `zh`）、`tomato-reverse`、`tomato-index`、`tomato-sidebar-collapsed`（仅 `sidebar.persistent=true` 时记录桌面端目录折叠状态，`1` / `0`；移动端与 `persistent=false` 时不写本地））；右侧阅读设置栏顶部为首页图标（`#tm-home`，`assets/icons/home.svg`，点击返回站点首页 `path_prefix` 根路径）。当分卷 / 时间 / 标签三个筛选**同时启用且都有数据**时，三个下拉收拢为单个 `Filter` 按钮（`#tm-filter-btn`，i18n `filter.button`），点击展开为**二级级联下拉**（`#tm-filter-menu`）：左侧一级分类（Volumes / Time / Tags，对应 `filter.volume` / `filter.month` / `filter.tag`），右侧显示当前分类的二级选项（分卷含「全部 / 无分卷」、时间 / 标签项带数量），选择后应用筛选、关闭菜单并让 Filter 按钮高亮；级联菜单固定高度 200px（切换分类不改变高度），左下角另有一键清空图标按钮（`assets/icons/filter-clear.svg`，i18n `filter.clear`），点击清空全部分卷 / 时间 / 标签筛选（无任何筛选时按钮置灰）。任一筛选未启用或无数据时仍分别显示原单独下拉。当根路由设置了非空 `logo`（未设置时回退 `cover`，兼容旧键 `cover_image`）时，目录顶部标题区分为左右两栏：标题区默认由内容与封面共同撑开，最高限制为 150px（`max-height`，含内边距）；左侧封面始终 70px 宽并按原图比例展示（不拉伸高度），且不会因标题/简介为空而被裁切；封面（LOGO）本身是链接，点击返回站点首页（`path_prefix` 根路径）；右侧显示标题与副标题，副标题超出可用高度时自动省略（`...`）。未设置封面时保持单栏。封面地址支持绝对 URL 原样使用，相对路径会去除 `assets/` 前缀并按输出根目录拼上 `path_prefix`（`assets/` 内容构建时提升到输出根目录），加载失败时回退为单栏。当 `build.with_remark: true` 且文章 Front Matter 的 `remark` 非空时，文章页与目录页首篇正文前在 `.tm-content` 内以 `<blockquote class="tm-remark-note">` 展示其渲染结果（继承引用块样式，字号 `0.86em`、行高 `1.8`，引用块及其中段落 `text-indent: 0` 取消首行缩进，样式位于 `assets/css/tomato.css`）。页面数据使用文章页的 `chapters` 扁平章节列表；目录页（首页）使用 `lead` 直接展示目录子树中按章节列表顺序的第一篇文章正文（含上一章/下一章），侧栏使用 `chapters` 渲染与文章页一致的目录（分卷/倒序/序号），结构与文章页相同；统计页与友链页的侧栏也使用同一 `chapters` 列表与控件，保持目录完整、可用；侧边栏底部右侧显示 `v{{ build.version }}` 版本链接（`<a>`），新窗口跳转该版本的 GitHub Release 页面（`{git.repo}/releases/tag/v{version}`），悬浮提示（`title`）显示完整纯文本 `build.powered_by_text`。正文表格使用低饱和度主题色配色：表头为暗调番茄色（亮色 `--tm-table-head-bg: #ad5642`、暗色 `#8a4d3f`）底，亮色主题下白字、暗色主题下浅色字；边框与奇偶行条纹使用同色系但降低饱和度的独立变量（`--tm-table-border`、`--tm-table-stripe`），不再直接取高饱和强调色，避免白天 / 夜间过亮。文章页与目录页（首页）的 Meta 信息行在末尾展示文章标签（`tags` / `lead.tags`，多个标签以 ` · ` 分隔），并提供「复制链接」按钮（无额外样式，随 Meta 文本），点击复制当前页面 URL（优先 `navigator.clipboard`，不可用时回退 `execCommand`），成功后按钮短暂显示「已复制」。Meta 行末尾还有「朗读」按钮（`#tm-tts`，`.tm-tts`，i18n `tts.read`），点击后由 `reader.js` 逐段朗读正文（详见 §5.1.1）。Meta 行中的日期默认只显示 `YYYY-MM-DD`（`format_date`），点击后切换为完整 `YYYY-MM-DD HH:MM:SS`（`format_datetime`，再次点击恢复），按钮带 `meta.showTime` 的 title/aria-label 提示。根目录（`/`）页面 `<title>` 固定为 `首页 | 主标题`（`site.title`），子目录页面仍为 `目录名 | 主标题`。样式位于 `assets/css/tomato.css`，交互位于 `assets/js/tomato.js`，首屏引导位于 `assets/js/tomato-boot.js`（见 §5.1.2）：目录布局、主题模式、字号与语言均在首帧渲染前写入 `<html>`，待翻译文案在翻译完成前隐藏，因此打开页面时不会出现侧边栏滑动或中英文整页切换。

### 5.1.1 共享阅读脚本（`reader.js`）

`tomato` 与 `pixel` 主题的所有页面（`home.html` / `page.html` / `stats.html` / `friends.html` / `search.html`）在 `camus.js` 之后加载 `assets/js/reader.js`，提供共享的阅读增强能力：复制时追加来源、朗读（TTS）、屏蔽用户选中。脚本不依赖主题私有逻辑，配置全部来自 `camus.js` 写入的全局对象；配置缺失时使用脚本内置默认值。

**配置：`window.CAMUS_THEME_SETTINGS`**（`camus.js`）

```js
window.CAMUS_THEME_SETTINGS = {
  TTS: {
    enabled: true,
    rate: 1.5,
    pitch: 1,
    volume: 1,
    voice: "",
    lang: "",
    skipCode: true
  },
  copy: {
    enabled: true,
    appendTitle: true,
    appendUrl: true
  }
};
```

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `TTS.enabled` | boolean | `true` | 朗读总开关；`false` 时隐藏朗读按钮且不初始化朗读逻辑 |
| `TTS.rate` | number | `1.5` | 语速，取值范围 `0.1`–`10`（约 1.5 倍速）；超范围按边界截断 |
| `TTS.pitch` | number | `1` | 音调，取值范围 `0`–`2` |
| `TTS.volume` | number | `1` | 音量，取值范围 `0`–`1` |
| `TTS.voice` | string | `""` | 音色名（`SpeechSynthesisVoice.name`）；留空表示使用系统默认音色 |
| `TTS.lang` | string | `""` | 朗读语言，如 `zh-CN`、`en-US`；留空表示跟随页面 `<html lang>` |
| `TTS.skipCode` | boolean | `true` | 是否跳过代码块（`<pre>`） |
| `copy.enabled` | boolean | `true` | 复制追加总开关；`false` 时不拦截复制事件 |
| `copy.appendTitle` | boolean | `true` | 是否追加页面标题（`document.title`） |
| `copy.appendUrl` | boolean | `true` | 是否追加原文链接 |

音色解析规则：先按 `TTS.voice` 精确匹配音色名，再退化为不区分大小写的包含匹配；**配置的音色在当前系统不可用时自动回退到默认音色**（优先取语言前缀匹配页面语言的本地音色 `localService`，其次同语言音色，最后系统首个音色）。可用音色随系统 / 浏览器而变，可在浏览器控制台执行 `speechSynthesis.getVoices()` 查看；常用音色见 `camus.js` 中的注释（macOS 的 `Alex` / `Ting-Ting` / `Meijia` 等，Windows 的 `Microsoft Huihui Desktop - Chinese (Simplified, PRC)` / `Microsoft Zira Desktop - English (United States)` 等）。

**复制追加来源**：监听 `document` 的 `copy` 事件，当用户复制的是正文选区时，剪贴板内容变为「选中文本 + 空行 + 页面标题 + 换行 + 原文链接」；原文链接优先取页面 `<link rel="canonical">` 的地址（缺省时取当前地址 `location.href`）。同时写入 `text/plain` 与 `text/html` 两种剪贴板格式（HTML 追加到 `</body>` 之前）。

**朗读（TTS）**：

| 元素 | 约定 | 说明 |
|---|---|---|
| 按钮 | `[data-tts-toggle]` | `tomato` 为 `#tm-tts`（Meta 行末尾，`.tm-tts`），`pixel` 为 `.chapter-meta .tts-button`（字数统计行末尾） |
| 正文容器 | `[data-tts-content]` | `tomato` 为 `.tm-content`，`pixel` 为 `.chapter-content`；缺省时回退 `.tm-content, .chapter-content` |

- 点击按钮开始朗读，再次点击暂停，继续点击恢复，读完自动停止；按钮文案随状态切换（`朗读` / `暂停` / `继续`，tomato 走 `tts.read` / `tts.pause` / `tts.resume` i18n）。
- 正文按块级元素（`p` / 标题 / `li` / `blockquote` / 表格单元格等）切分为「行」，逐行朗读：当前行加高亮类 `camus-tts-current`（样式由脚本注入，颜色等集中在 `--camus-tts-highlight-bg` / `--camus-tts-highlight-border` / `--camus-tts-highlight-radius`），并 `scrollIntoView({ behavior: "smooth", block: "center" })` 同步页面滚动；`TTS.skipCode=true` 时跳过 `<pre>` 代码块。
- 浏览器不支持 `speechSynthesis` 时按钮置灰并提示「当前浏览器不支持朗读」；朗读状态与高亮均为页面内状态，刷新即丢失（不写 `localStorage`）。

**屏蔽用户选中**：`window.CAMUS_TOMATO.selection.blocked=true` 时注入 `user-select: none` 样式（`html` / `body`，表单控件除外），正文无法选中；该开关由 `reader.js` 统一处理，对 `tomato` 与 `pixel` 主题同时生效。

### 5.1.2 首屏引导（`tomato-boot.js`）

`tomato` 主题的所有页面在 `<head>` 中按 `camus.js` → `tomato-boot.js` 的顺序加载脚本。`tomato-boot.js`（`assets/js/tomato-boot.js`）在首帧渲染前同步完成状态初始化，消除两类跳变：

| 跳变 | 原因（修复前） | 处理 |
|---|---|---|
| 侧边栏先展开再收起 / 滑出 | 服务端渲染的页面默认「常驻目录」，脚本加载后才按配置切换为抽屉或折叠模式，侧边栏（`transform`）与正文（`margin-left`）带着 `0.28s` 过渡动画二次移动 | 首帧前把布局状态写入 `<html>` 的类（`tm-collapsed` / `tm-drawer-mode`），样式表的过渡不会触发 |
| 界面文案先英文后中文 | 服务端渲染为英文，脚本按配置 / 浏览器语言切换为中文，首帧出现英文文案后整页切换 | 首帧前解析出目标语言并写入 `<html lang>` / `data-lang-mode`，同时给 `<html>` 加 `tm-boot` 标记隐藏待翻译文案，翻译完成后再解除 |

首屏引导在 `<head>` 中完成的事情：

| 项 | 取值来源 | 写入位置 |
|---|---|---|
| 主题模式 | `localStorage` 的 `tomato-theme`（`auto` / `light` / `dark`），缺省 `auto` | `<html data-theme>` / `<html data-theme-mode>` |
| 字号与字体 | `localStorage` 的 `tomato-font-size`，缺省取 `font.size`（14–40px）；字体取 `font.family` | `--tm-font-size` / `--tm-font-family` |
| 语言 | `localStorage` 的 `tomato-lang`（`auto` / `en` / `zh`）→ `language.default` → 浏览器语言（`zh*` 判为中文） | `<html lang>` / `<html data-lang-mode>` |
| 目录布局 | `sidebar.persistent` / `sidebar.defaultVisible` + `localStorage` 的 `tomato-sidebar-collapsed` | `<html>` 的 `tm-collapsed` / `tm-drawer-mode` 类 |
| 文档标题 | `data-page` + `data-site-title`（模板写入 `<html>`） | `document.title` |

- 模板把主题名、页面类型与站点标题写在 `<html>` 上（`data-camus-theme` / `data-page` / `data-site-title`），以便 `<head>` 中的脚本在 `<body>` 解析前即可读取。
- `tm-boot` 期间样式表隐藏待翻译元素（`[data-i18n]` / `[data-i18n-placeholder]` / `.tm-tool-label` / `.tm-readtime` / `.tm-chart`）：`visibility: hidden` 不改变元素占位，布局不移动，首帧也不会出现错误语言的文案。`tomato.js` 完成翻译后移除该标记，并把 `window.CAMUS_I18N.ready` 置为 `true`。
- 兜底：若 `tomato.js` 未执行（加载失败等），引导脚本在 `3s` 后检查 `window.CAMUS_I18N.ready`，未就绪则移除 `tm-boot`，避免文案长期不可见；未启用 JavaScript 时引导脚本不运行，页面保持服务端渲染的文案。
- `tomato-boot.js` 同时持有 i18n 词表并暴露 `window.CAMUS_I18N`（`current()` / `mode()` / `enabled()` / `t()` / `setMode()`），`tomato.js` 复用该接口；`tomato-boot.js` 缺失时 `tomato.js` 保留服务端渲染的文案，不显示 key。

## 5.2 Markdown 渲染

`render_markdown(html, engine, opt)`（`render.cpp`）：

- 仅支持 `engine == "cmark-gfm"`；其它引擎 `logging::fatal("unsupported engine type ...")`。
- 使用 cmark-gfm 解析器 API（`cmark_parser_new` / `feed` / `finish` / `cmark_render_html`），失败返回空串。
- 固定注册并启用常用 GFM 扩展：`table`（表格）、`strikethrough`（删除线）、`autolink`（自动链接）、`tasklist`（任务列表）；因此 HTML 与 PDF 均支持这些语法。
- 选项位由顶层 `html.build` 映射（见 §3.4），Debug/RelWithDebInfo 构建默认带 `CMARK_OPT_SOURCEPOS`；启用表格后 `TABLE_PREFER_STYLE_ATTRIBUTES` 生效（输出 `style="text-align: ..."` 而非 `align`）。

## 5.3 文章渲染流程

`render_single_article()`（`writer.cpp:317`）：

```mermaid
flowchart TD
    A[contents 以换行连接为 markdown] --> C[计算有效字数与阅读时长, 累加统计]
    C --> D[cmark-gfm 渲染 Markdown -> html]
    D --> E[html 作为 inja 模板, 以配置 JSON 渲染]
    E --> F[组装文章数据 j]
    F --> G[inja 渲染 page.html]
    G --> H[HTML 后处理替换]
    H --> I[写入 link_url 与 real_url]
```

- **Markdown 内联模板**：Markdown 渲染后的 HTML 会再用配置 JSON 做一次 inja 渲染，因此正文中可使用 `{{ build.version }}` 等配置变量（注意与 Markdown 语法/花括号冲突时的转义需求）。
- `display_name` 也会先经 inja 渲染，再清洗 `/`、`\`、`'`、`"` 为空格（§4.5）。

## 5.4 inja 自定义函数

在 `writer` 构造时注册（`writer.cpp:661-689`），可在任意主题模板/正文中使用：

| 函数 | 签名 | 行为 | 示例 |
|---|---|---|---|
| `format_datetime` | `format_datetime(unix_ts)` → string | UTC `%Y-%m-%d %H:%M:%S` | `{{ format_datetime(page.write_time) }}` |
| `format_date` | `format_date(unix_ts)` → string | UTC `%Y-%m-%d` | `{{ format_date(page.write_time) }}` |
| `with_prefix` | `with_prefix(path)` → string | `clean_path(path, public_url.path_prefix)` | `{{ with_prefix("index.html") }}` |

## 5.5 文章页渲染数据

`render_single_article` 组装的 JSON `j`（`writer.cpp:359-369`）由配置数据叠加节点数据得到：

| 键 | 结构 | 说明 |
|---|---|---|
| `camus` / `source_dir` / `assets_dir` / `sitemap` / `filename_case` / `public_url` / `protocol` / `domain_name` / `path_prefix` / `render` / `friends` / `site` / `route` / `git` / `build` | 见 §3.7 | 站点配置 |
| `title` | 字符串 | 文章显示名（来自节点 `to_json`） |
| `write_time` | 数字 | 文章时间戳 |
| `path` | 字符串 | 节点 `real_url` 加上 `public_url.path_prefix` 的完整链接（主题直接作 `href`） |
| `is_dir` | bool | 文章为 false |
| `link_path` | 字符串 | 短链路径，无短链时为空 |
| `tags` | 数组 | 文章标签 |
| `toc` | 数组 | 顶级目录/文章项（见 §5.6） |
| `page.title` | 字符串 | 同 `display_name` |
| `page.write_time` | 数字 | 同上 |
| `page.description` | 字符串 | 固定为空串 |
| `page.remark` | 字符串 | `build.with_remark: true`（或调试模式）时 Front Matter `remark` 字段经 Markdown + inja 渲染后的 HTML；未开启或字段为空时为空串；PDF 中同样以 `<blockquote class="pdf-remark-note">` 展示（见 §6.10） |
| `page.contents` | 字符串 | 已渲染的正文 HTML |
| `stats.word_count` | 数字 | 有效字数 |
| `stats.read_min` | 数字 | 阅读分钟数（整数；`<1` 时主题显示「小于1分钟」） |
| `nav.next_path` / `nav.next_title` | 字符串 | 下一篇（按更新时间更旧） |
| `nav.prev_path` / `nav.prev_title` | 字符串 | 上一篇（按更新时间更新） |
| `nav.chapter_prev_path` / `nav.chapter_prev_title` | 字符串 | 上一章（按更新时间降序，最新在前） |
| `nav.chapter_next_path` / `nav.chapter_next_title` | 字符串 | 下一章（按更新时间降序，最新在前） |
| `chapters` | 数组 | 全部非 `hidden` 文章的扁平章节列表，按更新时间降序（最新在前，时间相同按源路径升序）；每项含 `title`、`path`、`write_time`、`tags`（标签数组）、`current`（是否为当前文章）、`volume`（所属目录的祖先链显示标题：从一级分卷到直接父目录的 `display_name` 以 `·` 连接，如 `分卷名·二级分卷名`；根目录下的文章为空串）与 `volume_key`（所属目录路径，用于分组；根目录下的文章均为空串）。供 `tomato` 等阅读主题渲染章节目录与标签筛选 |
| `render_data.stats/page/nav` | 对象 | 节点自带的渲染数据（与顶层 `stats/page/nav` 同源） |

`page.html` 渲染后还会做 HTML 后处理（见 §5.8）。

## 5.6 TOC 数据项

`build_toc_items()` 取根节点直接子节点中 `visibility` 既不是 `hidden` 也不是 `hidden_in_toc` 的项，序列化为 `catalog_node` JSON，并按 `html.sort` 排序（默认目录优先，再按 `write_time` 降序，时间相同按 `path` 升序，见 §3.3.2）。该数组用于文章页/统计页的导航。

`emit_toc` / `emit_friends` 中会对每个目录页构造：

| 键 | 结构 | 说明 |
|---|---|---|
| `parent.url` | 字符串 | 父目录 `link_url` 加上 `public_url.path_prefix` 的完整链接；根目录为空 |
| `parent.label` | 字符串 | 父目录显示名；父目录为根时固定为 `/` |
| `items` | 数组 | 当前目录直接子节点（过滤 `hidden` 与 `hidden_in_toc`；按 `html.sort` 排序，默认目录优先、时间降序、`path` 升序） |
| `current` | 对象 | 当前目录节点 JSON（含 `render_data`）；其中 `current.path` 被覆盖为相对目录树路径（根为 `/`） |
| `lead` | 对象 | 当前目录子树中按**章节列表顺序**（`html.sort`，默认 `write_time` 降序、时间相同按路径升序）的第一篇非 `hidden` 文章（无则不存在），因此与侧栏编号第 1 篇一致：`title`、`path`、`write_time`、`contents`（已渲染正文 HTML）、`remark`（`build.with_remark: true` 时 `remark` 字段渲染后的 HTML，否则空串）、`word_count`、`read_min`（整数）、`tags`（数组）、`nav`（上一章/下一章）；目录页由 `tomato` 用于直接展示正文 |
| `chapters` | 数组 | 与文章页相同的扁平章节列表（含 `tags` / `volume` / `volume_key`）；`tomato` 的目录页侧栏据此渲染分卷、时间、标签、倒序、序号等，并把 `lead` 标记为当前章节 |
| 其余键 | — | `conf_.json()` 的顶层键（`camus/source_dir/assets_dir/sitemap/filename_case/public_url/protocol/domain_name/path_prefix/render/friends/site/route/git/build`）被合并进来 |


注意：这些目录页数据是「父级 + 子项 + 当前目录」结构，不是完整递归树。

## 5.7 统计页与友链页数据

- 统计页：`{ ...conf, toc, stats, chapters }`，其中 `stats` 为对象：
  - `all`：全站聚合；
  - 数字键（如 `"2025"`）：按年份聚合。
  - 每项字段：`articles`、`words`、`read_mins`、`min_time`、`max_time`、`tags`（数组）。
  - `chapters` 与文章页相同（见 §5.6），供侧栏渲染完整章节目录。
  - `stats_overview`：顶部概览卡片数据，含 `words`（总字数）、`articles`（文章数）、`days`（首篇到最新一篇的跨度天数，空站为 0）、`read_mins`（总阅读分钟数）。
  - `stats_monthly` / `stats_monthly_json`：按 UTC 年份分组的 12 个月月度统计（每月 `articles` / `words`，缺失月份为 0）；`stats_monthly_json` 为同一对象的 JSON 字符串，供模板写入 script 标签。
  - `tag_stats`：标签统计数组，每项含 `tag`、`articles`、`words`，按文章数降序、字数降序、标签名升序排序（详见 §6.5）。
- 友链页：`{ ...conf, toc, friends, chapters }`，`friends` 为 §3.6 的数组，`chapters` 同上。

## 5.8 HTML 后处理

文章页最终 HTML 会执行一组替换（`strings::replace(..., map, deep=true)`）：

| 查找 | 替换 |
|---|---|
| ` 00:00:00` | 空串 |
| `<img ` | `<img width="100%"` |

用途：去掉 UTC 时间中的零时分秒、让图片自适应宽度。Front Matter 分隔符在解析阶段已丢弃，正文中的 Markdown 水平线（`<hr>`）会被保留。

## 5.9 渲染错误处理

- 模板 inja 渲染异常：打印出错行号附近内容（`strings::mark_string`）后 `logging::fatal`，退出 127。
- Markdown 引擎缺失/不支持：`logging::fatal` 退出 127。
- 主题文件缺失：`logging::fatal` 退出 127。
- 文章 `link_url` 为空：`logging::fatal("make article failed ...")`。

持久性：渲染结果仅写入输出目录，可随时重建；无运行期缓存（除数据目录中的主题文件与内存队列）。

## 5.10 PDF 模板与样式

PDF 的 HTML 模板与打印样式不再硬编码在 `writer.cpp`，而是作为独立资源放在 `theme/pdf/`（常量 `CAMUS_PDF_THEME_DIR`，`config.h.in`）：

| 文件/目录 | 常量 | 作用 |
|---|---|---|
| `theme/pdf/page.html` | `CAMUS_PDF_TEMPLATE_NAME` | 完整 PDF 中间 HTML 文档模板（inja） |
| `theme/pdf/style.css` | `CAMUS_PDF_STYLE_NAME` | 打印样式，由模板通过 `{{ pdf.style }}` 内联到 `<style>` |
| `theme/pdf/fonts.css` | `CAMUS_PDF_FONTS_NAME` | 字体样式（`@font-face` 与 `body` 的 `font-family`），通过 `{{ pdf.fonts }}` 内联 |
| `assets/fonts/` | `CAMUS_PDF_FONTS_DIR` | 站点与 PDF 共用的字体目录；构建时复制到 `dist/pdf/fonts/`，供 `fonts.css` 以 `fonts/...` 引用 |

加载顺序（`writer::emit_pdf()` → `read_pdf_theme_file()`，`writer.cpp`）：

1. 工作目录 `theme/pdf/<file>`（显式本地覆盖）。
2. `paths::find_resource("theme/pdf/<file>")`：先 `.camus/theme/pdf/<file>`（`-c --full` 复制），再平台数据目录。
3. `page.html` / `style.css` 均不存在时 `logging::fatal("read pdf theme content failed name=...")`，退出 127；`fonts.css` 可选，缺失时 `pdf.fonts` 为空串并继续生成。

`page.html` 使用 inja 渲染，上下文为 §3.7 的配置 JSON 加上 `pdf` 对象：

| 键 | 类型 | 说明 |
|---|---|---|
| `pdf.lang` | 字符串 | 站点标题非空时为 `zh-CN`，否则为 `en` |
| `pdf.title` | 字符串 | 已 HTML 转义的封面标题（站点标题为空时回退 `Camus`） |
| `pdf.style` | 字符串 | `style.css` 经配置 JSON 渲染后的内容，末尾追加由 `pdf.page` 生成的 `:root { --pdf-font-size }`、`@page { size; margin }` 与 `@page cover { size; margin: 0 }` 覆盖规则（可写 inja 配置变量；另提供顶层 `pdf_page_offset` 供页码偏移使用） |
| `pdf.page` | 对象 | `size`、`margin`、`font_size`，来自配置 `pdf.page`；默认 `A4` / `20mm 18mm` / `10pt`，空值回退默认，`font_size` 非 pt 或非法时回退 `10pt` |
| `pdf.fonts` | 字符串 | `fonts.css` 经配置 JSON 渲染后的内容；文件缺失时为空串 |
| `pdf.asset_style` | 布尔 | 站点输出 `css/style.css` 是否存在并成功复制为 `dist/pdf/assets.css`；默认模板为真时在 `<style>` 前输出 `<link rel="stylesheet" href="assets.css">`，保证 PDF 主题样式优先 |
| `pdf.cover` | 对象 | `eyebrow`、`title`、`subtitle`、`description`、`meta`（生成日期）、`image`（根 `SUMMARY.md` 的 `cover` 指向有效文件时为其复制后的文件名，否则空串）、`has_image`（是否存在有效封面图；空串在 inja 中为真值，模板须用该布尔值判断）；标题等字段按模板需要预转义；默认模板优先输出整页封面图，无图时输出 `title`、`subtitle` |
| `pdf.title_page` | 对象 | `title`、`subtitle`、`description`（`site.description`），均按模板需要预转义 |
| `pdf.meta` | 对象 | `article_count`、`generated_at`、`domain`、`has_domain`（域名是否为空）、`version`；默认模板不显示 `article_count`，且 `has_domain` 为假时不输出站点行 |
| `pdf.labels` | 对象 | 预定义名称的本地化文案：`cover`（封面）、`title_page`（扉页）、`contents`（目录）、`site`（站点）、`generated`（生成时间）、`compiler`（编译器）。根据合并后 Markdown 的中文占比选择中文或英文，供扉页、TOC 标题与 PDF 书签大纲使用 |
| `pdf.toc` | 数组 | 按真实目录树输出，同层顺序由 `pdf.sort` 决定（见 §3.3.1）。每项含 `anchor`、`index`、`number`（两位序号）、`title`（HTML 转义）、`outline_title`（纯文本，供 PDF 书签使用）、`tags`、`page`（1 起始页码；解析不到时为空串）、`page_label`（`{:03}` 三位补零页码；解析不到时为空串）、`depth`（相对根目录的显示层级，根目录下为 0）、`is_dir`，年份分组项另有 `is_year=true`。目录节点 `anchor`/`number`/`tags`/`page`/`page_label` 为空，只作分组标题；文章节点 `anchor` 为 `pdf-article-{n}`；按年分卷时年份项 `anchor` 为 `pdf-year-{n}` 并带页号（可跳转）。`title`/`tags` 已转义 |
| `pdf.articles` | 数组 | 每项 `anchor`、`index`、`number`、`title`、`tags`、`content`；`content` 为渲染后的文章 HTML，**未转义** |
| `pdf.has_year_sections` | 布尔 | `pdf.sort` 含 `time_asc` / `time_desc` 且 `pdf.auto_volume != disable` 时为真，表示启用了按年分卷；默认模板据此决定遍历 `pdf.sections` 还是 `pdf.articles` |
| `pdf.sections` | 数组 | 按年分卷时的线性渲染序列：年份项 `{kind:"year", anchor, title, subtitle}`（`subtitle` 为日期跨度 · 文章数 · 字数），文章项 `{kind:"article", article:{...}}`（内层结构同 `pdf.articles` 单项）。非按年分卷时为空数组 |

- 默认模板的扉页与目录使用 `pdf.labels` 提供的标签（`site` / `generated` / `compiler` / `contents`），不输出文章数；扉页元信息按 `site → generated → compiler` 顺序排列，`site` 行为空（`pdf.meta.has_domain` 为假）时整行省略；`compiler` 行显示 `Camus v{version}` 并链接到对应 GitHub release。
- **预定义名称语言**：`emit_pdf()` 在合并 Markdown 后调用 `chinese_ratio()`（按 UTF-8 解码为码点，统计 CJK 汉字与中文标点、ASCII 字母数量），中文占比 `> 50%` 时 `pdf.labels` 使用中文（封面 / 目录 / 站点 / 生成时间 / 编译器），否则使用英文（Cover / Contents / Site / Generated / Compiler）。默认模板的标题页、目录标题与 `pdf::write_outline()` 注入的书签大纲均使用该标签；自定义模板可读取 `pdf.labels` 保持一致。
- 页码从正文第一篇文章开始计为第 1 页（不再生成独立的引导页）：封面使用命名页 `page: cover`（四边 0 边距、整页铺满复制后的封面图），扉页、目录使用命名页 `page: front`，其 `@bottom-center` 内容为空；`html { font-size: var(--pdf-font-size); counter-reset: page {{ pdf_page_offset }}; }` 整体偏移页计数。默认模板在 `<body>` 顶部放置 `display: none` 的 `#pdf-cover`、`#pdf-title-page`、`#pdf-toc` 链接，使浏览器在 PDF 中生成这些锚点的命名目标（分别对应封面、扉页、目录页）。
- 默认 `style.css` 通过 `@page { @bottom-center { content: counter(page, camus-page); color: #000; } }` 在正文页底部居中输出黑色页码。Chrome 不支持 `@counter-style` 的 `pad` 描述符，因此第二遍渲染前会由 `pdf::page_count()` 读取总页数，并追加一个 `@counter-style camus-page { system: fixed; first: 0; symbols: "001" "002" ... }` 覆盖样式，使页脚与目录页码统一为三位补零（页脚与 `pdf.toc[].page_label` 均从正文第 1 页起算，使用同一套正文页序）。
- 默认目录模板按 `pdf.toc[].depth` 缩进渲染多级目录：目录节点输出分组标题，文章节点输出标题与 `page_label`（三位补零页码）；不输出序号（`number`）与标签（`tags`），条目之间不画虚线下划线。最终 PDF 另由 `pdf::write_outline()` 按同一 `pdf.toc` 注入可交互书签大纲。
- **按年分卷**：当 `pdf.sort` 含 `time_asc` / `time_desc` 且 `pdf.auto_volume=by_year`（默认；`disable` 时关闭）时，PDF 自动按 UTC 年份分卷——年份成为一级分组（`pdf.toc` 中 `depth=0`、`is_dir=true`、`is_year=true`，大纲中同样是一级条目且可跳转到年份页），该年的文章/子目录整体嵌套在年份下（子目录组标题降为二级）。默认模板为每个年份输出独立的一页（`.pdf-year`，`page: front` 不显示页脚页码）：大标题为年份，副标题为 `开始日期 ~ 结束日期 · 文章数 · 字数`（未知时间归入「未知时间 / Unknown」）。年份顺序跟随时间方向（`time_asc` 升序、`time_desc` 降序），年份内仍按 `pdf.sort` 排序。未给时间键（如仅 `[file_first]`）时不按年分卷，模板回退到 `pdf.articles`。
- **两遍渲染**：第一次生成 PDF 后解析其命名目标（anchor → 页对象）得到各锚点物理页码；以目录中第一篇文章（`pdf-article-1`）的物理页计算 `pdf_page_offset = 1 - first_article_page`，回填 `pdf.toc[].page = article_page + pdf_page_offset` 并重新渲染 `pdf.style` 与 HTML，再次打印 PDF。解析失败时保留第一遍产物（目录页码为空、目录锚点仍可跳转）。目录页码列在首遍即占位固定宽度，避免第二遍排版位移。

- `style.css` 与 `fonts.css` 先以配置 JSON 单独渲染（可使用 `{{ build.version }}`、`{{ site.title }}` 等配置变量），再分别作为 `pdf.style` / `pdf.fonts` 字符串插入 `page.html`；`page.html` 自身以「配置 JSON + `pdf` 对象」渲染。插入的样式内容不会被二次解析。第二遍打印前会再以更新后的 `pdf_page_offset` 重新渲染一次 `pdf.style`。
- 站点资源中的 `assets/css/style.css`（构建后位于 `dist/html/css/style.css`）会在 PDF 阶段复制为 `dist/pdf/assets.css`，由默认模板以 `<link>` 引在 PDF 内联样式之前，因此不会覆盖 `theme/pdf/style.css`（PDF 主题规则在后、优先级更高）；文件不存在时 `pdf.asset_style` 为假、不输出该 `<link>`。
- `body` 的字体定义默认位于 `fonts.css`，`style.css` 只保留颜色、行高等打印样式。`fonts.css` 中的自定义字体示例默认被注释：将字体文件放入 `assets/fonts/`，取消 `@font-face` 与 `body` 覆盖注释即可启用。
- 站点资源 `assets/fonts/`（构建后位于 `dist/html/fonts/`）会在写 `dist/pdf/index.html` 前递归复制到 `dist/pdf/fonts/`，因此 `url("fonts/<file>.ttf")` 相对 `dist/pdf/index.html` 可正常加载；目录缺失时跳过复制。
- 默认模板的封面/扉页/目录/文章分页样式保持一致，其中封面为整页满铺图片（来源为根 `SUMMARY.md` 的 `cover`）、扉页字号较封面缩小且内容靠上、内容区占满可用宽度、目录按真实目录树多级缩进；用户可整体替换 `page.html`，或只覆盖 `style.css` / `fonts.css`（字体文件放在站点 `assets/fonts/`）。
- 默认 `style.css` 的所有字号均以 `calc(var(--pdf-font-size) * <比例>)` 表示（页脚、正文、标题、代码、表格、封面、扉页、目录等），根元素 `font-size` 也取该变量，因此修改 `pdf.page.font_size` 会整体等比例缩放，最终排版单位为 `pt`。
- PDF 中的围栏代码块会**逐行显示行号**：程序在页面 HTML 中把每个 `<pre><code>` 的内容按行拆成 `<span class="pdf-code-line">`（空行也保留），默认 `style.css` 用 CSS counter（`pre { counter-reset: pdf-code-line }` + `.pdf-code-line { counter-increment }`）在每行左侧渲染灰色行号。行内容由 cmark 输出、仅对 `<pre><code>` 处理，行内 `<code>` 不受影响；该处理只作用于 PDF 中间 HTML，不改变站点输出。
- 输出 `dist/pdf/index.html` 是模板渲染结果；`dist/pdf/index.md` 仍由程序生成，不受模板影响。
- 页面写入成功与否只影响 PDF 阶段；`page.html`/`style.css` 缺失属于配置错误，会以致命错误退出（与普通主题缺失一致）。
- 模板/样式/字体源文件持久于工作目录 `theme/pdf`、`.camus` 或数据目录；生成的 `dist/pdf` 产物可随时重建。
