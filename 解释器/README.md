# Lattice 解释器

这里是 Lattice 的**唯一解释器**，只有 C 语言版，没有另一种语言的解释器版本。

```text
解释器/
├── README.md
└── C语言版/
    ├── lattice-c                 # 命令行与终端 REPL 可执行程序
    ├── Lattice-C.app/            # 可双击的 macOS 原生应用
    ├── Makefile
    ├── Info.plist                # 应用包的元数据
    ├── include/lattice.h         # 公共 C API
    ├── src/
    │   ├── lattice.c             # 词法、解析、静态检查、解释器、有限域求解器
    │   ├── cli.c                 # 命令行、管道 stdin 和 REPL
    │   ├── app.c                 # C 调 AppKit 的原生编辑窗口
    │   └── examples_embed.h      # 编译进解释器的五个示例
    └── tests/
        ├── test.sh               # 86 条 CLI / 语言 / 应用回归
        └── test_interactions.py  # 195 条多通道交互验收
```

## 构建

在仓库根目录：

```bash
make -C 解释器/C语言版
```

在 `解释器/C语言版` 目录里也可以直接执行 `make`。构建使用系统 Clang 和 macOS AppKit：

- `make`：生成 `lattice-c` 和 `Lattice-C.app`。
- `make test`：重新构建并运行 `tests/test.sh`。
- `make clean`：删除本目录的构建对象和两个可执行产物。

解释器核心 `src/lattice.c` 只依赖 C11 标准库；`lattice-c` 不依赖 AppKit，`Lattice-C.app` 和 `app.c` 才链接系统 AppKit。没有 Cargo、Node、Python 或外部库是运行时依赖；测试脚本是开发工具，不被产品读取。

## 命令行和 REPL

从目录内或仓库根都可以运行 `lattice-c`。以下等价写法以仓库根为工作目录：

```bash
./解释器/C语言版/lattice-c               # 没有参数：终端是 TTY 时进入 REPL，否则读整段 stdin
./解释器/C语言版/lattice-c repl          # 进入 REPL
./解释器/C语言版/lattice-c run FILE.lat  # 执行源文件
./解释器/C语言版/lattice-c eval '源码'   # 执行命令行给出的源码
./解释器/C语言版/lattice-c example N     # 执行内嵌示例 1..5，不读磁盘上的示例
./解释器/C语言版/lattice-c examples      # 列出内嵌示例
./解释器/C语言版/lattice-c --help
./解释器/C语言版/lattice-c --version
```

`--help` 给出完整用法。`eval`、`run` 和内置示例共享同一输出路径：正常输出写 stdout，`Lattice-fout [regel N]: 说明` 写 stderr，语言错误退出码为 1，成功为 0。文件输入和源码都按 UTF-8 读取；含 NUL 的源文件会被命令行拒绝。

### REPL 约定

- 输入一条或多条语句，用**空行**提交整段程序。只输入 `{` 或一段表达式时，行尾会显示续行提示符，等括号配对后仍等空行。
- 每次提交都是独立的新程序；不会保留上次提交的变量或函数。要一次运行多个相关语句，把它们一起输入后用空行提交。
- `.help` 显示内置语法速查，`.examples` 列出示例，`.example N` 直接运行内嵌示例，`.run` 立即运行完整且括号已配对的内容，`.clear` 丢弃待提交缓冲，`.version` 显示版本，`.quit` 退出。
- `.quit` 丢弃未提交的缓冲后退出；EOF（交互终端里是 Ctrl-D）则先尝试运行剩余缓冲，完整程序会执行，不完整程序会报语法错误，然后退出。待提交内容为空时 EOF 直接退出。
- 管道输入 `repl` 时同样用空行分隔提交；不带参数而 stdin 是管道时，整段 stdin 按一个程序执行，不出现准备输入提示符。

完整语法、错误信息和求值顺序见 [Lattice 语法规则](../文档/Lattice语法规则.md)，入门内容见 [入门教程](../文档/入门教程.md)。

## 原生应用

在 Finder 中双击 `解释器/C语言版/Lattice-C.app`。窗口由原生 AppKit 控件组成：

- 可编辑的源代码区；
- “▶ 运行”“下一示例 →”“清空输出”“语法说明”四个按钮；
- 显示解数、求解赋值次数或错误位置的状态行；
- 输出区显示 `toon` 的结果，或者完整的 `Lattice-fout ...`。

应用默认打开内嵌的数独示例。点击“运行”执行当前代码；语言错误会把输出文字变红，并在状态行给出错误行。成功时状态行显示最后解数和解数查找中的候选赋值总数。五个示例和语法速查都在可执行文件中，应用不读 HTML、JavaScript、CSS、Shell 启动脚本或外部页面。

`lees` 的相对路径取决于进程的当前目录；从 Finder 启动应用时这个目录由 LaunchServices 决定。需要可预测的相对路径时，在终端从仓库根目录使用 `lattice-c`。

## 实现说明

`src/lattice.c` 是手写的纯 C 实现：

1. `lex_source` 读取 UTF-8 源文本并产生带行号的 token，跳过 `#` 行注释，识别关键字和 Unicode 标识符。
2. `parse_program` 用递归下降解析成带行号的 AST；表达式优先级和 EBNF 见语法规则。
3. `validate_program` 收集全部用户函数、检查域名/变量/参数/作用域，并对约束做静态类型推导。
4. `rt_execute` 按源码顺序执行顶层语句；函数调用使用独立的词法环境，值带有引用计数字符串。
5. 遇到 `oplossen` 时，`rt_solve` 取之前已声明的模型变量与约束做深度优先搜索；每层最多检查到不可满足的部分赋值时剪枝，每个解执行一次块体。
6. 求解块内的打印行由 `LatticeResult.lines` 捕获；浏览器用它显示解矩阵。输出、解数、累计赋值次数和错误行也在结果中。

核心 API 是：

```c
int lattice_run_source(const char *source, LatticeResult *result);
void lattice_result_free(LatticeResult *result);
```

结构体、字段和错误格式见 `include/lattice.h`。`app.c` 使用 C 和 Objective-C runtime 的 C 函数构造窗口、文本视图、按钮、菜单和 delegate；不包含 Objective-C 源文件。浏览器同样通过 `lattice_run_source` 和 `lattice_result_free` 调用这里的解释器，不链接另一套 Lattice 实现。

## 测试

在 `解释器/C语言版`：

```bash
make test
python3 tests/test_interactions.py
```

`tests/test.sh` 不访问网络，使用临时目录，包含 86 条断言；`tests/test_interactions.py` 包含 195 条断言，需要普通终端环境以创建真实伪终端。测试入口和覆盖详情见 [测试说明](../文档/测试说明.md)。
