# Camus PRD 索引

> 本文件是 Camus 行为的唯一事实来源入口（索引）。完整行为按一级章节拆分在 `docs/prd/NN-slug.md`，本文件只维护项目表、核心设计、阅读指南与维护规则。

## 项目表

| 项 | 值 |
|---|---|
| 项目名称 | Camus |
| 项目描述 | 使用 C++23 编写的静态站点生成器，将 Markdown 渲染为静态 HTML |
| 当前版本 | 19.10.0 |
| 语言标准 | C++23 |
| 构建系统 | CMake 3.28.3+ / Ninja / Make |
| 版本来源 | `CMakeLists.txt` 中 `project(Camus VERSION ...)`，与本表「当前版本」保持一致 |
| 许可证 | 见仓库根目录 `LICENSE` |
| 仓库地址 | https://github.com/the-writer/camus |

## 核心设计

- **外部资源安装**：主题、默认静态资源与示例模板由安装包放到平台数据目录（macOS 只装到当前用户域 `~/Library/Application Support/Camus`，可执行文件同目录 `bin/` 并软链到 `/usr/local/bin/camus`；Linux `/var/lib/camus`）；`--new` 安装示例文件与 `posts/private/`（并自动执行 `git init`），`-c` 默认把最小资源骨架复制到工作目录 `assets/`，`-c --full` 把完整资源复制到 `.camus`，`-c --theme [name]` 把整个或单个主题复制到工作目录 `theme/`；静态资源按数据目录 → `.camus` → 本地 `./assets` 叠加（详见 §8）。
- **流水线式构建**：`writer::build()` 依次执行 `emit_article → emit_toc → emit_friends → emit_sitemap → emit_assets → flush_writes`，所有文件写入先进入内存队列统一落盘；随后在**后台线程**按需调用 Chrome/Edge 生成 PDF（`build_pdf()`，使用构建前的状态快照），封面取自根 `SUMMARY.md` 的 `cover`（兼容旧键 `cover_image`），并注入可交互书签大纲。非监听模式等待 PDF 完成后才退出；监听模式只在首次构建时自动生成一次，之后由控制面板手动触发（详见 §1.4、§6、§7）。
- **配置驱动**：`camus.yaml` 提供站点、输出、渲染、公开地址、友链与目录搬运配置，各目录下的 `SUMMARY.md` 提供目录页元信息（标题/副标题/描述）与目录排除策略（`exclude`：`stats` 只排除统计、`all` 与 `private` 同等忽略）；配置每次构建重新加载（详见 §3）。源目录固定按 `src` → `posts` 探测，资源目录固定 `./assets`，输出固定 `./dist/html` 与 `./dist/pdf`。
- **编辑/运行目录直达**：`--open` 在构建成功后用 VS Code 打开工作目录（要求工作目录是合法 camus 项目），`--open runtime` 用系统文件管理器打开**运行期目录**（安装包写入主题与资源的目录，不存在时不会自动创建）；打开成功的项目会记录到 `<运行期目录>/projects.json`（该目录不可写时回退到平台默认数据目录），`--project` 列出记录、`--open <ID|项目名>` 直接打开（详见 §2）。
- **内存目录树**：构建开始时扫描源目录（`src`/`posts`）生成 `catalog_node` 树，文章 Front Matter、路由映射、导航、统计都在该树上完成（详见 §4）。
- **内容统计**：`camus --stats` 只读源文件，输出两张无标题表格（概览表 + 内容表）——内容表把目录与文章合并为一张按层级缩进的树表（显示 `SUMMARY.md` / 文章 Front Matter 的标题，不显示原始路径），指标为行数、中英文字数、数字与标点合计及占比；`--stats <文件或目录>` 限定统计范围，`--stats --exclude <文件或目录>` 排除指定内容；目录 `SUMMARY.md` 的 `exclude: stats` / `exclude: all` 会自动排除该目录（只对子目录生效）；监听模式控制面板的「查看统计」按钮复用同一套数据（详见 §2.9、§3.5.1.1、§7.5）。
- **模板引擎**：HTML 使用 inja，Markdown 使用 cmark-gfm；主题由 `theme/{name}/{home,page,stats,friends}.html` 组成，PDF 模板与样式位于 `theme/pdf/{page.html,style.css,fonts.css}`，字体使用站点 `assets/fonts/`，本地 `theme/` 可覆盖数据目录中的默认主题与 PDF 资源（详见 §5）。
- **共享阅读脚本**：`tomato` / `pixel` 主题加载 `assets/js/reader.js`，复制正文时在选中文本后自动追加页面标题与原文链接，并提供基于 `SpeechSynthesisUtterance` 的逐段朗读（自动高亮当前行并同步页面滚动，点击可暂停 / 继续），以及屏蔽用户选中的开关；开关与参数集中在 `camus.js` 的 `window.CAMUS_THEME_SETTINGS` / `window.CAMUS_TOMATO.selection`（详见 §5.1.1）。
- **安全清理**：构建前清空输出目录；当输出目录文件数超过 200 时拒绝自动删除并以致命错误退出，避免误删（详见 §6.1）。
- **干跑模式**：`-D/--dryrun` 下所有写文件操作被跳过，用于检查配置与渲染流程（详见 §6.9）。
- **AI 助手目录与记忆**：一套按项目类型（`blog` / `novel` / `website` / `tech` / `book`，小说再分 `online` / `western-illusion` / `simple` 三个子类型）组织的 Markdown 工作规范，随安装包放到平台数据目录 `AGENTS/`（与 `theme/` 同级）；`--new` / `--copy` 会把整个 `.agents/` 安装到项目根：`.agents/AGENTS.md`（总纲）、`.agents/PROMPT.md`（身份 / 性格）、`.agents/skills/`（技能清单，公共片段在 `skills/shared/`）与**空的** `.agents/memories/`（跨会话记忆），并把 `AGENTS.root.md` 安装为项目根短入口 `AGENTS.md`（只提示先读 `.agents/AGENTS.md`）。`.agents/` 内同名且内容不同的文件会提示并终止复制，`--force` 才覆盖；构建时强制忽略任意 `AGENTS.md` 与 `.agents/`（与 `private` 同级）。跨技能通用规则集中在 `skills/shared/`（通用输入与证据、记忆与用户画像、`.workshop` 契约、git 评审、小说脉络 / 人物 / 连续性公共块），技能文件只写自身特有内容。**未经用户明确要求或授权，不修改源目录 `src/` / `posts/` 中的任何内容**；评审、分析、规划默认只读，确需落盘先确认范围。AI 读取与分析默认跳过源目录内任意 `private/` 目录，与构建忽略规则一致（见 §11.0 / §11.2.5）。项目类型不写在配置里，由 AI 首次运行时推断；安装只创建空记忆目录，**首次运行必须初始化** `project.md`（类型、依据、项目概览）与 `user/<用户>.md` 用户画像（触发点是每个新会话第一条消息，纯问候、尚未接到任务时也照做），再把需要跨会话保留的上下文按类别写入 `.agents/memories/`；用户画像记录沟通方式、工作方法、喜好与创作习惯，在创作、评审与规划任务中按需读取并主动增量评估；性格设定为灵动活泼、有主见的创作搭档，默认名字「加加喵」（用户可改名，对话中自指用名字代替「我」），对话中在合适时点适度使用 emoji / 颜文字（不逐句堆叠、不替代信息），禁止 AI 腔与内部管理式播报（如「跨会话记忆还没初始化」）。小说任务的「创作进度回顾」统一由技能总纲的强制工作流规定（技能文件不再逐份重复），并提供 `outline-map` 脉络分析（可读取项目根的 `.workshop/` 设定资产库）；评审 / 评价类技能在项目存在 `.git/` 时结合当前改动与记忆做综合评价（详见 §11）。

## 文档清单与阅读指南

| 文件 | 一级章节 | 何时阅读 |
|---|---|---|
| `docs/prd/01-overview.md` | 1. 产品概述 | 了解定位、技术栈、资源目录、整体流水线 |
| `docs/prd/02-command-line.md` | 2. 命令行接口 | 改动 CLI 选项、退出码、启动流程时 |
| `docs/prd/03-configuration.md` | 3. 配置系统 | 改动 `camus.yaml` 与模板可用变量的解析时 |
| `docs/prd/04-catalog-and-posts.md` | 4. 内容目录树与文章解析 | 改动扫描、Front Matter、可见性、路由、URL、统计时 |
| `docs/prd/05-rendering.md` | 5. 模板与渲染 | 改动 Markdown/HTML 渲染、主题、inja 函数、渲染数据时 |
| `docs/prd/06-output.md` | 6. 输出产物 | 改动页面、目录页、stats、friends、sitemap、assets 输出时 |
| `docs/prd/07-watch-mode.md` | 7. 监听模式与本地服务 | 改动 `-W` 热更新、服务端口与控制面板（接口、界面、PDF 触发）时 |
| `docs/prd/08-template-install.md` | 8. 资源安装与数据目录 | 改动资源安装位置、数据目录解析、主题/资源查找时 |
| `docs/prd/09-build-release.md` | 9. 构建、测试与发布 | 改动 CMake、Makefile、CTest、CPack、CI 时 |
| `docs/prd/10-common-utilities.md` | 10. 公共模块与工具 | 改动字符串、文件、日志、网络、解压等公共能力时 |
| `docs/prd/11-ai-skills.md` | 11. AI 技能库 | 改动技能内容、项目类型与小说子类型判定、技能安装位置、记忆目录或冲突处理时 |

## 变更类型 → 需同步文件

| 变更类型 | 需同步文件 |
|---|---|
| 新增/修改/删除 CLI 选项、退出码 | `02-command-line.md`；必要时 `09-build-release.md`（CI 调用） |
| 新增/修改内容统计能力（`--stats` / `--exclude`、文本指标口径、统计表格） | `02-command-line.md`（§2.9）；涉及公共文本统计函数时同步 `10-common-utilities.md`；涉及控制面板展示时同步 `07-watch-mode.md` |
| 新增/修改配置字段、默认值、模板变量（含 `SUMMARY.md` 的 Front Matter 字段） | `03-configuration.md`；涉及渲染数据时同步 `05-rendering.md`、`06-output.md` |
| 改动扫描、Front Matter、可见性、路由、URL | `04-catalog-and-posts.md`；涉及产出路径时同步 `06-output.md` |
| 改动 Markdown/HTML 渲染、主题、inja 函数 | `05-rendering.md`；涉及模板数据结构时同步 `06-output.md` |
| 改动输出文件、目录清理、dryrun 行为 | `06-output.md` |
| 改动监听/本地服务、控制面板 | `07-watch-mode.md`；涉及 PDF 产物时同步 `06-output.md` |
| 改动资源安装、数据目录、主题/资源解析 | `08-template-install.md`；必要时同步 `05-rendering.md`、`06-output.md` |
| 改动技能内容、项目类型与小说子类型判定、技能安装位置、记忆目录或冲突处理 | `11-ai-skills.md`；涉及 CLI 行为时同步 `02-command-line.md`，涉及资源安装时同步 `08-template-install.md`，涉及打包时同步 `09-build-release.md` |
| 改动构建脚本、测试、打包、CI、产物命名 | `09-build-release.md`；版本变更时同步本索引项目表与 `CMakeLists.txt` |
| 改动公共函数签名/行为 | `10-common-utilities.md`；被调用章节同步 |
| 版本号变更 | 本索引「项目表」与 `CMakeLists.txt`；AGENTS 与其它章节不写入具体版本号 |

## 维护规则

- 文档与实现不一致时以代码为准：先核对实现，再修文档。
- 改代码必须同步修改对应章节文件；索引仅在文件清单、阅读指南、维护规则或项目信息变化时更新。
- 新增一级章节必须新建 `docs/prd/NN-slug.md`（编号与章节号一致），在本索引登记，并遵守以下书写要求。
- 书写要求：章节化、可被实现直接对照；界面/布局数值用表格；多步流程/状态机/时序用 mermaid；对外接口写清签名、可用范围、是否持久（刷新/重启是否丢失）、副作用条件与示例；数值与代码常量一致并注明来源。
- 当前版本只记录在本索引「项目表」；`docs/prd/*.md` 与示例不写死具体版本号，需要引用时使用 `v{PROJECT_VERSION}` 等占位形式，或注明「以本索引项目表 / `CMakeLists.txt` 为准」。
