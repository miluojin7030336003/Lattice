# Lattice 示例

五个示例同时存在于三处：

- 本目录的 `.lat` 源文件；
- 编译进 C 解释器的一组内嵌副本，用 `lattice-c example N` 或原生应用里的“下一示例”访问；
- 编译进浏览器的副本，用于 Werkbank 的“示例”列表。

因此在终端和应用里运行示例都不依赖本目录的文件。要编辑和运行自己的副本，请使用这里的源文件。

```bash
# 从仓库根目录运行
./解释器/C语言版/lattice-c run 示例/getallenpuzzel.lat
./解释器/C语言版/lattice-c run 示例/mini_sudoku.lat

# 或运行编译进解释器的副本
./解释器/C语言版/lattice-c example 3
```

| N | 文件 | 内容 | 结果 |
|---:|---|---|---|
| 1 | `getallenpuzzel.lat` | 三个 1..9 的数字，和为条件、大小关系和两两不同 | 28 个解 |
| 2 | `kaartkleuren.lat` | 三个地区、三种颜色的邻接地图着色 | 6 个解 |
| 3 | `mini_sudoku.lat` | 4×4 数独，行、列、2×2 宫约束；六个给定数字 | 唯一解 |
| 4 | `som_drietal.lat` | 三个递增、两两不同且和为 15 的数字 | 8 个解 |
| 5 | `taalrondleiding.lat` | 变量、循环、`als`、递归函数、`lees` 读文本 | 语言总览 |

`taalrondleiding.lat` 会读取 `示例/bericht.txt`。它的路径相对于**进程当前目录**，所以要在仓库根目录用上面的命令运行；如果从别的目录启动，`lees` 会找不到这个文件。其他四个示例不读文件，可以从任意目录运行。

最短的完整模型可以看 `getallenpuzzel.lat`，最简单的计数循环在 `taalrondleiding.lat`。入门讲解见 [入门教程](../文档/入门教程.md)，完整规则见 [Lattice 语法规则](../文档/Lattice语法规则.md)。

> 本目录里的 `bericht.txt` 是 `taalrondleiding.lat` 读取的小文本；`solutions` 和 `assignments` 等计数在解释器或浏览器运行后显示，不写回源文件。
