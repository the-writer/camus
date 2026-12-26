# Camus

<p align="center">
  <img src="example/assets/avatar.png" alt="Camus" width="128" height="128">
</p>

Camus 是一个使用 C++23 编写的静态站点生成器，读取 Markdown 文章与主题模板并渲染为静态 HTML 站点，面向希望拥有轻量发布流程的个人与团队。

<a href="README.md">English</a>

## 安装

在 macOS（Apple Silicon）或 Linux（amd64）上，一条命令安装最新版：

```bash
curl -fsSL https://raw.githubusercontent.com/the-writer/camus/main/scripts/install.sh | bash
```

## 环境要求

- CMake 3.28+
- Ninja（推荐）或 Make
- 支持 C++23 的工具链
- 可选：Chrome/Chromium/Edge（用于生成 PDF）

## 构建

```bash
git submodule update --init --recursive
make build          # 产物：build/release/bin/camus
```

## 快速开始

仓库自带完整示例 `example/`：

```bash
cd example
../build/release/bin/camus --build
```

在空目录中新建站点：

```bash
mkdir my-site && cd my-site
/path/to/camus --new .  # 安装示例 camus.yaml、posts（含 SUMMARY.md 与 posts/private/）、.gitignore 与 Justfile
/path/to/camus --build # 构建
```

`camus` 优先从 `src/` 读取 Markdown，不存在时回退 `posts/`。生成的站点写入 `dist/html/`（配置 PDF 时另写入 `dist/pdf/`）。只有显式指定 `--build`、`-W` 或 `--check` 时才会构建；直接运行 `camus` 只打印用法。

### 常用命令

| 命令 | 说明 |
|---|---|
| `camus` | 打印用法（不构建） |
| `camus --build` | 构建站点 |
| `camus -w <dir> --build` | 构建指定工作目录中的站点 |
| `camus -W` | 监听文件变化并启动本地服务（隐含构建） |
| `camus -D --build` | 干跑：解析与渲染，但不写文件 |
| `camus --check` | 校验配置、资源与 PDF 设置，执行干跑构建，并以表格输出渲染产物与输出目录当前内容 |
| `camus --stats [路径]` | 统计内容规模（行数、中英文字数、数字与标点合计及占比），输出两张无标题表格（概览表 + 按目录层级缩进的内容表）；带值时只统计指定文件或目录，`--exclude` 可排除指定内容 |
| `camus --update` | 检测最新 GitHub release，并下载安装 |
| `camus --update check` | 只检测最新 GitHub release 并输出下载链接（不下载、不安装） |
| `camus --new <dir>` | 创建站点目录并安装示例文件（含 AI 技能） |
| `camus --create <path>` | 在 `src/` 或 `posts/` 下创建带初始模板的文章 `.md`（自动创建缺失目录；最后一级为文件名） |
| `camus --repo [url]` | 执行 `git init`；提供地址时设置 `origin` |
| `camus --new <dir> --repo <url>` | 创建、安装并初始化 git |
| `camus -c` | 把最小可编辑资源（`assets/css/style.css`、`assets/js/camus.js`，并创建空 `assets/fonts/`）复制到 `./assets`；已有 `src/` 或 `posts/` 时跳过示例 `posts/`，完成后打印复制结果表格 |
| `camus -c --full` | 把完整内置资源树复制到 `./.camus` |
| `camus -c --theme` | 把整个 `theme/` 复制到 `./theme`，并创建最小 `assets/` |
| `camus -c --theme <name>` | 把 `theme/<name>/` 复制到 `./theme/<name>`，并创建最小 `assets/` |
| `camus -c -f` | 强制重装所选资源 |
| `camus --open` | 在 VS Code 中打开工作目录（不构建） |
| `camus --open runtime` | 用文件管理器打开数据目录（不构建） |

## 配置

站点由一个主配置文件与可选的目录元信息驱动：

- `camus.yaml`：站点、输出、渲染、友链与搬运配置
- `SUMMARY.md`：可选的目录元信息（`title` / `subtitle` / `description` / `cover` / `logo`）与目录排除（`exclude`）

### `camus.yaml`

```yaml
# 站点对外访问地址，会自动拆解为 protocol/domain_name/path_prefix：
# https://the-writer.github.io/camus/ -> https:// + the-writer.github.io + /camus
public_url: https://the-writer.github.io/camus/

theme: terminal
pdf:
  engine: chrome           # 设为 disable 时跳过 PDF 生成
  sort: file_first         # file_first / dir_first / mixed
  build:
    - --headless
    - --print-to-pdf={{dest_dir}}/index.pdf
  page:
    size: A4
    margin: 20mm 18mm
html:
  build:                   # cmark-gfm 选项
    - DEFAULT
    - SMART
    - FOOTNOTES
  copy_pdf: false          # 为 true 时把生成的 PDF 复制到 HTML 输出根目录
  download_logo: false    # 为 true 时 HTML 使用下载到本地的 URL logo（未设置时回退 cover；PDF 始终下载 cover）

friends:
  - title: Alex
    link_url: https://github.com/o8x/camus
    image_url: https://the-writer.github.io/camus/logo.png
    desc: What's past is prologue.

# 目录搬运规则（build.transfer），并定义文本替换（build.env）
build:
  sitemap: true            # 生成 sitemap.xml
  filename_case: keep      # keep | uuid | sha1 | seq (non-keep flattens output)
  rss: true                # 生成 feed.xml
  transfer:
    - path: /introduction
      transfers:
        - source: .
          target: /intro/Well-known
  env:
    assets_cdn: ''         # ${env.ASSETS_CDN}，默认空
```

所有标量配置项都可用 `CAMUS_<PATH>` 环境变量覆盖（如 `pdf.page.size` → `CAMUS_PDF_PAGE_SIZE`、`html.copy_pdf` → `CAMUS_HTML_COPY_PDF`、`html.download_logo` → `CAMUS_HTML_DOWNLOAD_LOGO`、`theme` → `CAMUS_THEME`）；数组/列表（`html.build`、`pdf.build`、`friends`、`build`）不支持注入。

`public_url` 可带协议也可省略：省略时默认 `https://`，末尾多余的 `/` 会被归一化。它用于绝对链接、sitemap 与 PDF 封面信息。

### 目录元信息（`SUMMARY.md`）

源目录树中的任意目录都可以放置 `SUMMARY.md` 来描述该目录。`SUMMARY.md` 仅作为元信息，不会被当作文章渲染。

```markdown
---
title: Well-known musicals
subtitle: 可选的简短摘要
cover: assets/cover.jpg
logo: assets/logo.png
---

可选的目录页简介。
```

解析规则：

- `title` / `subtitle` / `description` / `cover` / `logo` 可写在可选的 YAML Front Matter 中；旧键 `cover_image` 仍作为 `cover` 的别名兼容。
- 根目录 `SUMMARY.md` 的 `cover` 用作 PDF 封面；相对路径以 `camus.yaml` 所在目录为起点，找不到时依次回退到源目录与站点 `assets` 目录，绝对路径直接使用。
- `logo` 用作 HTML 主题图片；未设置时 HTML 回退到 `cover`（从而兼容旧的 `cover_image`）。
- 缺少 `title` 时使用正文中第一个 `# 标题`。
- 缺少 `description` 时使用剩余正文。
- 未设置的字段继承根目录；根目录的 `SUMMARY.md`（`posts/SUMMARY.md` 或 `src/SUMMARY.md`）定义站点标题/副标题/简介。
- 元信息中的换行会转换为 `<br />`。
- Front Matter 的 `exclude` 控制目录排除：`stats` 表示该目录不参与内容统计（`--stats` 与控制面板「查看统计」都会忽略它）；`all` 表示与 `private` 同等处理（任何环节都忽略）。该字段只对子目录生效，源目录自身（第一级 `SUMMARY.md`）的 `exclude` 无效。

### 搬运规则

`camus.yaml` 的 `build` 段把某个目录的内容映射到另一个输出位置（旧键 `transfer` 仍兼容）。每项包含 `path` 与 `transfers` 列表：

| 字段 | 必填 | 说明 |
|---|---|---|
| `path` | 是 | 相对于源目录的路径。 |
| `transfers[].source` | 是 | 源路径。`.` 或 `/` 表示目录自身；其它值拼接到 `path` 之下。 |
| `transfers[].target` | 是 | 目标输出目录，作为该目录的对外路径。 |

示例：

```yaml
build:
  # posts/introduction/** -> /intro/Well-known/**
  - path: /introduction
    transfers:
      - source: .
        target: /intro/Well-known

  # posts/Don Juan/** -> /M/**
  - path: /Don Juan
    transfers:
      - source: .
        target: /M

  # 只搬运子目录：
  # posts/guide/advanced/** -> /docs/advanced/**
  - path: /guide
    transfers:
      - source: advanced
        target: /docs/advanced
```

说明：

- 搬运是整目录映射：源目录下的所有文件（含嵌套子目录）都会输出到 `target` 之下。
- 不设置搬运时保留原目录路径。
- 根路径 `/` 不能使用搬运。
- 路径中包含 `private` 段会被忽略并打印警告；`private` 目录本身也不会进入源目录树。

## 文章

Markdown 文件放在 `src/` 或 `posts/` 下。可选 YAML Front Matter 位于 `---` 之间（文件首行必须为 `---` 才会启用；支持注释、引号、`|` / `>` 多行文本与序列等标准 YAML 语法）：

```markdown
---
title: |
  My article
create-time: 2026-01-01
tags:
  - notes
  - cpp
visibility: open
---
```

支持 `title`、`short-path`、`create-time`、`visibility`（`open` / `hidden` / `hidden_in_toc`）、`tags`（YAML 序列，仍兼容旧的 JSON 数组字符串）与 `private`（字符串，默认忽略；`build.with_private: true` 时读取，并在 `tomato` / `pixel` 主题中于正文前以较小的引用块展示）等字段。`hidden` 文章不渲染；`hidden_in_toc` 文章正常渲染，但不进入 TOC/导航列表。

## 主题与模板函数

主题包含 `home.html`、`page.html`、`stats.html`、`friends.html`，加载顺序为 `theme/{name}/` → `.camus/theme/{name}/` → 平台数据目录。所有内置主题都会引用公共入口 `assets/css/style.css` 与 `assets/js/camus.js`（默认空文件，可在本地 `./assets` 覆盖）。模板使用 [inja](https://github.com/pantor/inja)，可直接访问解析后的配置，并提供：

| 函数 | 说明 |
|---|---|
| `{{ with_prefix("/css/site.css") }}` | 为路径加上 `path_prefix` |

## 输出

```text
dist/
├── html/            # 静态 HTML 站点（目录页、文章、stats、friends、sitemap）
└── pdf/             # pdf.engine 非空且不为 disable 时生成
```
