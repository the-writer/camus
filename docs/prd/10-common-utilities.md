# 10. 公共模块与工具

位置：`common/common/`。这些为内部公共 API（C++），非对外网络接口；无持久化状态（除非明确写文件）。

## 10.1 字符串 `strings`（`common/common/str/str.h`）

| 签名 | 行为 |
|---|---|
| `std::string rand_string(uint16_t len = 4)` | 返回 `len` 个随机数字字符（函数名为历史遗留） |
| `std::string uuid_v4()` | 生成标准 36 字符 UUID v4 |
| `std::string sha1_hex(const std::string&)` | 计算 SHA1 并返回小写十六进制字符串 |
| `std::string trim_space(const std::string&)` | 去除两端空白 `" \n\r\t\f\v"` |
| `std::string trim_left/trim_right/trim(s, remove)` | 循环移除两端出现的指定子串 |
| `std::vector<std::string> split(string_view s, char delim)` | 按字符拆分（`getline` 语义） |
| `std::vector<std::string> split(string_view s, string_view delim, size_t n = 0)` | 按子串拆分，`n>0` 时最多 `n` 段 |
| `std::string replace(str, from, to)` | 全部替换（自左向右，跳过已替换部分） |
| `std::string replace(str, map, bool deep=false)` | 依次应用映射；`deep=true` 时再应用一轮 |
| `std::string replace_nocase(str, from, to)` | 把 `from` 当正则、忽略大小写替换 |
| `std::string string_join(vec, delimiter)` | 拼接 |
| `std::string url_encode(value)` | 仅保留字母数字与 `-_.~`，其余转 `%XX` 大写 |
| `std::string to_lower(string_view)` | ASCII 小写 |
| `coloring_*` / `coloring(text, color)` | ANSI 颜色包装 |
| `uint32_t utf8_decode(str, index, length&)` | 解码一个 UTF-8 字符：返回码点并写入字符长度；非法字节返回 `0xFFFD` 且长度 1 |
| `size_t get_display_width(str)` | 终端显示宽度：东亚宽字符（CJK、假名、全角形式、常用 emoji 等，见 `WIDE_RANGES`）计 2 列，组合记号与零宽字符计 0 列，其余（含东亚 Ambiguous 区，如 `—` `…` `“”`）计 1 列 |
| `std::string padding_left(str, width)` | 右侧补空格到指定显示宽度 |
| `uint16_t estimate_effective_length(str)` | `CJK + (字母+数字)/5` 向上取整 |
| `uint16_t estimate_reading_minutes(text)` | `effective_length / 300.0` 截断；常量 `READING_SPEED=300.0` |
| `std::string mark_string(text, target_line, column)` | 打印目标行附近 3 行，调试用 |
| `constexpr uint64_t make_hash(str)` | FNV-1a 64 位 + 混淆收尾 |
| `template T convert_type<T>(std::string)` | 转整数/浮点/字符串，不支持类型 `panic` |
| `split_pair<T>(s, delim, trim=false)` | 按分隔符拆成两段；段数不为 2 时返回空 `{}` |

## 10.2 文件系统 `filesystem`（`common/common/filesystem/filesystem.h`）

| 签名 | 行为 |
|---|---|
| `int write_file(path, content)` | 覆盖写入；成功返回内容长度，打开失败返回 `-1` |
| `std::string read_file(name, bool trim=false)` | 读全文件；打开失败返回 `"Could not open file: <绝对路径>"`（调用方需注意） |
| `std::string clean_path(path, prefix="")` | `lexically_normal(prefix + "/" + path)`；`//` 归一为 `/` |
| `path clean_path_prefix(path, prefix, absolute=false)` | 取相对前缀的路径 |
| `bool path_empty(path)` | **不存在返回 false**；存在且为空目录返回 true |
| `int scan_path_files(path, max_scan=200)` | 递归计数，超过 `max_scan` 截止 |
| `path get_self_path(arg0)` | Linux 读 `/proc/self/exe`，macOS 用 `_NSGetExecutablePath`+`realpath`，否则回退 `arg0` |
| `std::string path_abs(path)` | `absolute()` 后把 `//` 替换为 `/` |
| `void empty_path(path, safe_check=false, auto_create=false)` | 递归删除；`safe_check` 时文件数 >200 触发 fatal；`auto_create` 删除后重建 |
| `bool path_equal(p1, p2, clean_check=false)` | 先字符串比较，再 `equivalent`，失败则 `weakly_canonical`；`clean_check` 时再比较 `clean_path` |
| `bool path_writable(path)` | 路径是已存在目录且当前用户对其可写（`access(W_OK)`）时返回 true；否则 false |

## 10.3 时间与随机 `functions`（`common/common/functions/functions.h`）

| 签名 | 行为 |
|---|---|
| `std::string get_now_time(format="%Y-%m-%d %H:%M:%S")` | 本地时间格式化 |
| `uint64_t rand_int(min, max)` | 均匀随机整数（含端点） |
| `time_t datetime_to_unix(datetime)` | 无空格按 `%Y-%m-%d`，有空格按 `%Y-%m-%d %H:%M:%S`，**UTC**（`timegm`） |
| `std::string format_time_t(ts, format="%Y-%m-%d %H:%M:%S")` | **UTC**（`gmtime`）格式化 |

## 10.4 日志与错误

`logging`（`common/common/logging/logging.h`）：

| 级别 | 值 | 标签 |
|---|---|---|
| `DEBUG_LEVEL` | 1 | `[DEBU]`（无颜色） |
| `INFO_LEVEL` | 2 | `[INFO]`（绿） |
| `WARN_LEVEL` | 3 | `[WARN]`（黄） |
| `ERROR_LEVEL` | 4 | `[ERRO]`（红） |
| `FATAL_LEVEL` | 5 | `[FATA]`（品红） |

- 默认级别 `INFO_LEVEL`；`set_level(level)` 返回新级别。
- 输出格式：`<本地时间> [LEVL] <内容>`，内容两端空白被裁剪，`$HOME` 替换为 `~`。
- 自定义标签：`print_log(level, tag, content)` 与 `info_tag(tag, format, ...)` 可用任意标签（如 `[UPDT]`）替换默认级别标签，颜色仍按级别着色。
- `print_log_inline(level, tag, content)` 输出同样前缀但**不换行**，并在每行前输出 `\r\033[2K` 清空整行，用于终端内原地刷新的进度（调用方需确认 stdout 为终端）。
- 仅当 stdout 是终端、未设置 `NO_COLOR`、且存在 `TERM` 时使用颜色。
- `logging::fatal(...)` 打印后 `std::exit(127)`。
- `error::panic(...)` 等价于 `logging::fatal(...)`（`common/common/error/error.h`）。
- **退出阶段安全**：日志互斥量与输出通道都不随静态对象销毁。
  - 互斥量为「泄漏单例」（`common/common/logging/logging.cpp` 的 `log_mutex()`），进程退出时不执行 `pthread_mutex_destroy`。
  - 输出直接写 C 层 `stdout`（`fwrite` + `fflush`），不使用会在静态析构阶段被销毁的 `std::cout`。
  - 原因：进程退出（`std::exit` / 静态对象析构）时后台线程（自动更新、PDF 构建）仍可能在打印日志。若锁到已销毁的互斥量，macOS 会返回 `EINVAL`，libc++ 抛出 `std::system_error("mutex lock failed: Invalid argument")`；该异常无人捕获会直接终止进程。
- `render::render_markdown` 的 `std::once_flag` 同样为「泄漏单例」（`common/common/render/render.cpp` 的 `once_registry()`），避免退出阶段其它线程调用 `std::call_once` 时命中已销毁对象。

## 10.5 网络 `net`（`common/common/net/net.h`）

`std::string get_local_addr(const std::string& dns_server = "114.114.114.114")`：

- 创建 UDP socket，向 DNS 服务器地址 `connect`（不发送数据），通过 `getsockname` 取本机 IPv4。
- 成功时原样返回取得的 IPv4 地址，不做 fake-ip 网段改写。
- 任一步失败返回空串。用于监听模式日志中展示可访问地址（服务本身绑定 `0.0.0.0`）。

## 10.6 平台路径 `paths`（`common/common/paths/paths.h`）

| 签名 | 行为 |
|---|---|
| `path data_dir()` | macOS 返回 `$HOME/Library/Application Support/Camus`（`$HOME` 缺失时回退 `/Library/Application Support/Camus`）；Linux 返回 `/var/lib/camus` |
| `std::vector<path> data_dirs()` | 按优先级返回候选数据目录；macOS 追加系统级 `/Library/Application Support/Camus`（旧版系统域安装的只读回退） |
| `path runtime_dir()` | 运行期目录：候选数据目录中第一个包含 `theme/` 的目录（安装包写入主题的位置）；没有候选目录包含 `theme/` 时回退到 `data_dir()`。`--open runtime` 打开它，`projects.json` 也优先写入它 |
| `path local_data_dir()` | 返回工作目录 `.camus`（`CAMUS_LOCAL_DATA_DIR`） |
| `path find(relative_path)` | 在候选数据目录下查找相对路径，返回第一个存在的路径；找不到返回空路径 |
| `path find_resource(relative_path)` | 先查 `.camus/relative`，再调用 `find`；找不到返回空路径 |
| `path find_local_or_resource(relative_path)` | 先查工作目录下的相对路径（显式本地覆盖），再调用 `find_resource`；找不到返回空路径 |
| `path source_data_dir()` | 返回第一个同时包含 `theme/` 与 `assets/` 的数据目录，供 `-c` 使用 |
| `path default_assets_dir()` | 优先 `.camus/assets`，其次 `resource_assets_dir()`；找不到返回空路径 |
| `path resource_assets_dir()` | 返回第一个存在且非空的数据目录 `assets/`（不含 `.camus` 覆盖）；找不到返回空路径 |

- 常量来源：`config.h.in` 的 `CAMUS_LOCAL_DATA_DIR`、`CAMUS_DATA_DIR_MACOS` 与 `CAMUS_DATA_DIR_LINUX`。
- 供 `--new` 安装示例文件、`-c` 复制最小/完整资源（§8.2）、主题查找（§5.1、§8.3）与静态资源输出（§6.8、§8.3）使用；构建过程不写入数据目录。

## 10.7 命令行 `cmdline`（`common/common/cmdline/cmdline.h`）

- `cmdline::parser`：`add(name, short_name, desc, need, default_value)`、`parse(argc, argv)`、`exist(name)`、`get<T>(name)`、`rest()`、`usage()`、`error_full()`。
- 支持组合短选项、`--name=value`、`--name value`；未知选项进入错误列表。
- `adds<T>(...)` 声明可重复选项：`set()` 时把新值与已有值用 `,` 连接累积，因此 `--exclude a --exclude b` 与 `--exclude a,b` 等价；用 `gets<T>(name, ',')` 读取拆分后的列表。
- 主程序只用到了布尔开关与 `workdir` 字符串选项（§2）。

## 10.8 编译期常量（`config.h.in`）

| 宏 | 值/来源 | 含义 |
|---|---|---|
| `PROJECT_VERSION` | `CMakeLists.txt` 的 `project(... VERSION ...)` | 版本 |
| `PROJECT_VERSION_MAJOR/MINOR/PATCH` | 由项目版本自动拆分 | 版本分段 |
| `CMAKE_VERSION` | CMake 版本 | 构建工具版本 |
| `BUILD_TIMESTAMP` | 配置时间 | 构建时间 |
| `BUILD_TYPE` | 构建类型 | Debug/Release 等 |
| `CXX_STANDARD` | `23` | C++ 标准 |
| `GIT_FOUND`/`GIT_BRANCH`/`GIT_COMMIT_HASH` | Git 信息 | 版本输出与模板变量 |
| `GIT_REPO` | `https://github.com/o8x/camus` | 仓库地址 |
| `CAMUS_LOCAL_DATA_DIR` | `.camus` | 工作目录本地资源目录 |
| `CAMUS_DATA_DIR_MACOS` | `Library/Application Support/Camus` | macOS 用户数据目录（相对 `$HOME`） |
| `CAMUS_DATA_DIR_LINUX` | `/var/lib/camus` | Linux 数据目录 |
| `CAMUS_THEME_DIR` | `theme` | 主题目录名（`runtime_dir()` 以它判定安装包写入主题的目录） |
| `CAMUS_CONF_NAME` | `camus.yaml` | 主配置文件名 |
| `CAMUS_SUMMARY_NAME` | `SUMMARY.md` | 目录元信息文件名（源目录及子目录，扫描时跳过文章树） |
| `CAMUS_SEARCH_INDEX_NAME` | `9f3a7c1e.bin` | 搜索索引 manifest 文件名 |
| `CAMUS_SEARCH_PART_SIZE` | `32 * 1024` | 搜索索引分片大小（字节） |
| `CAMUS_OPEN_TARGET_PROJECT` | `project` | `--open` 默认目标：VS Code 打开工作目录 |
| `CAMUS_OPEN_TARGET_RUNTIME` | `runtime` | `--open` 目标：文件管理器打开运行期目录 |
| `CAMUS_PROJECTS_FILE` | `projects.json` | 项目清单文件名（优先位于运行期目录，不可写时回退数据目录，见 §2.8） |
| `CAMUS_PRIVATE_DIR` | `private` | 不参与扫描的私有目录名 |
| `CAMUS_PDF_THEME_DIR` | `theme/pdf` | PDF 模板与样式目录 |
| `CAMUS_PDF_TEMPLATE_NAME` | `page.html` | PDF 中间 HTML 模板文件名 |
| `CAMUS_PDF_STYLE_NAME` | `style.css` | PDF 打印样式文件名 |
| `CAMUS_PDF_FONTS_NAME` | `fonts.css` | PDF 字体样式文件名 |
| `CAMUS_PDF_FONTS_DIR` | `fonts` | 站点与 PDF 共用的字体目录名（`assets/fonts` → `dist/pdf/fonts`） |

## 10.9 文本统计 `text`（`common/common/text/text.h`）

| 签名 | 行为 |
|---|---|
| `std::string strip_front_matter(content)` | 去掉开头 `---` … `---` 的 YAML Front Matter，返回正文；没有 Front Matter 或没有结束标记时原样返回 |
| `metrics count_text(content)` | 统计纯文本：按 UTF-8 解码后逐字符分类计数，`words` 由 `chinese + ceil((english + digits) / 5)` 得出；不统计行数 |
| `metrics count_markdown(content)` | 统计 Markdown 正文：`lines` 为去掉 Front Matter 后的源文件行数，其余指标基于 `render::extract_markdown_text` 的可见文本 |
| `uint64_t symbol_count(metrics)` | 数字与标点合计（`digits + punctuation`）：统计表格中作为同一个指标「符号」展示 |

`metrics` 字段：

| 字段 | 含义 |
|---|---|
| `lines` | 行数（按 `\n` 分隔，末尾无换行时不额外计空行） |
| `words` | 字数：中文按字计，英文字母与数字按 5 个字符折算 1 字（与站点统计页 `word_count` 同口径） |
| `chinese` | 中文字数（CJK 基本区 U+4E00–U+9FFF 与扩展 A 区 U+3400–U+4DBF） |
| `english` | 英文字数（`A-Z`、`a-z`） |
| `digits` | 数字字符数量（`0-9`） |
| `punctuation` | 标点符号数量（Unicode 通用标点类 `P*` 的常用区间，见 `PUNCTUATION_RANGES`） |

- `operator+=` 按字段累加，用于目录与项目维度的汇总。
- 标点区间覆盖：ASCII 标点、Latin-1 标点、通用标点（U+2010–U+205E）、CJK 符号与标点（U+3001–U+303F）、竖排表意标点（U+FE10–U+FE6B）、全角形式（U+FF01–U+FF65）。
- 可见文本由 `render::extract_markdown_text`（§10.11）提供，已去掉标记语法、HTML 注释与代码，因此标记符号不计入标点。

## 10.10 表格 `table`（`common/common/table/table.h`）

| 签名 | 行为 |
|---|---|
| `void print(title, headers, rows)` | 打印一张对齐表格：标题（为空则不打印）+ 表头 + 分隔线 + 数据行；单元格按显示宽度对齐（东亚宽字符按 2 列计算），所有列（含最后一列）左对齐填充，每行与分隔线宽度一致；行中缺少的单元格按空字符串处理，多余的单元格忽略 |

- 标题以亮黄色输出并前置空行；标题为空时不输出标题行、也不输出前置空行。表头下方分隔线长度等于表格宽度（即各列显示宽度 + 列间 2 个空格之和）。
- 用于 `--check` 的检查报告（§3.9）、`--copy` 的复制结果（§8.2.5）、`--project` 的项目清单与 `--stats` 的统计表格（§2.9）。

## 10.11 Markdown 渲染 `render`（`common/common/render/render.h`）

| 签名 | 行为 |
|---|---|
| `std::string render_markdown(html, engine, opt)` | 渲染 Markdown 为 HTML；仅支持 `cmark-gfm`，其它引擎 `logging::fatal`（详见 §5.2） |
| `std::string extract_markdown_text(markdown, include_code = false)` | 提取 Markdown 的可见文本：遍历 cmark-gfm 语法树，只收集文本节点（`CMARK_NODE_TEXT`），软换行 / 硬换行输出 `\n`；`include_code` 为 true 时同时收集代码块与行内代码内容 |

- 与 `render_markdown` 使用同一套 GFM 扩展（`table`、`strikethrough`、`autolink`、`tasklist`）。
- 链接只保留链接文字（URL 不计入文本），图片保留替代文本，标题 / 列表 / 强调等标记符号不计入文本。
- 解析失败时返回空串。

## 10.12 子进程 `process`（`common/common/process/process.h`）

| 签名 | 行为 |
|---|---|
| `result run(const std::vector<std::string>& argv, const options& opts = {})` | 直接执行 `argv` 并等待结束；`argv[0]` 不含 `/` 时按 `PATH` 查找 |
| `std::string join(const std::vector<std::string>& argv)` | 把 `argv` 拼成便于日志阅读的命令行（每个参数单独加引号）；仅用于展示，不用于执行 |
| `void terminate_all(int signal_number = 15)` | 向本模块启动、且仍在运行的子进程发送信号；只发信号，不等待 |
| `bool has_running_children()` | 当前是否还有由本模块启动、且仍在运行的子进程 |

`result` 字段：`started`（是否成功启动）、`exit_code`（正常退出码，被信号终止时为 `-1`）、`term_signal`（被终止时的信号编号）、`error`（启动失败原因）。

`options` 字段：`silent_output`（stdout / stderr 都重定向到 `/dev/null`）、`stderr_file` / `stdout_file`（重定向到指定文件，空表示继承父进程）。

- **不使用 `std::system()`**：`system()` 在子进程运行期间会把**整个进程**的 `SIGINT` / `SIGQUIT` 处置改成 `SIG_IGN`（POSIX 规定），导致 `Ctrl+C` 被吞掉——监听模式表现为「按了 Ctrl+C 但程序不停、HTTP 服务仍在跑」。`process::run` 不修改父进程的信号处置，父进程的 `Ctrl+C` 始终有效。
- 直接执行 `argv` 而不经 shell，因此参数无需引号转义，含空格 / 引号的路径也能原样传递，也不存在 shell 注入面。
- 重定向用的 fd 在 `posix_spawn` **之后**才关闭：file actions 记录的是 fd 编号，提前关闭会让子进程拿到无效 fd（`posix_spawn` 返回 `EBADF`）。
- 运行中的子进程登记在模块内的进程表（互斥量为「泄漏单例」，避免退出阶段被销毁）；`terminate_all` / `has_running_children` 供中断退出时结束仍在运行的浏览器（§7.8）。
- 无持久化状态。

## 10.13 信号 `signals`（`common/common/signals/signals.h`）

| 签名 | 行为 |
|---|---|
| `void install_interrupt_handler()` | 用 `sigaction` 接管 `SIGINT` / `SIGTERM`；处理器只做原子计数（async-signal-safe），不设置 `SA_RESTART` |
| `void restore_default()` | 恢复 `SIGINT` / `SIGTERM` 的默认处置（终止进程） |
| `bool interrupted()` | 是否已收到中断信号 |
| `int interrupt_count()` | 收到的中断信号次数（`SIGINT` 与 `SIGTERM` 累计） |

- 计数器为无锁 `std::atomic<int>`，可在信号处理函数中安全读写。
- 仅监听模式注册（§7.8）；非监听模式保持默认行为，`Ctrl+C` 直接终止进程。
- 无持久化状态。

