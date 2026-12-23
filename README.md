# Dead Space Mobile: Restored · New Nintendo 3DS

[主项目 / Project hub](https://github.com/SomJsA/DeadSpaceMobile-Restored) · [English](#english)

**开发中，暂时没有可玩的版本。** 我想让玩家在 New Nintendo 3DS 上从新档进入第一章，走动、转身，抵达检查点，关机后还能从那里继续。

## 进展

原 touchHLE 路线给 New 3DS 带来了额外的运行开销。这次模拟器实测拿到了 **436 秒一帧的“好成绩”**。接下来会换用开销更低的实现方案，预计开发约一个月。

2026 年 12 月 22 日，Azahar 的 New 3DS 新档实跑显示了游戏引擎绘制的耳机提示，并采集到非静音游戏音频。本次运行在耳机提示期间继续加载启动资源，最终画面如下。

![Azahar 模拟 New 3DS 时显示的游戏耳机提示](screenshots/latest-startup.png)

难度选择、开场运镜、第一章操作和掌机实测仍待验证。

这里公开的是能脱离游戏数据单独构建的模块。它们使用自制输入来检查绘图、字体和存储行为。完整游戏、原版资源、存档和转译后的游戏代码均未收录。GitHub 自动生成的源码压缩包无法在掌机上直接运行。

| 模块 | 可以验证什么 |
| --- | --- |
| [图形](src/graphics) | 一部分 GLES 状态、合成几何图形、像素行距与方向 |
| [字体](src/font) | 读取字体表、顺序回调、裁切后写入字形图集 |
| [存储](src/storage) | 虚拟目录、写入中断后的恢复、跨进程重开 |
| [ARM 探针](probes) | ARMv6K 编译约束，以及单独的 ARMv7 / Thumb 自制输入样本 |

[运行检查 / Run the checks](#checks)

<a id="english"></a>
## English

**Early research. No playable build is available yet.** The first milestone is a fresh start in Chapter 1 on New Nintendo 3DS. I want to be able to move, turn, reach a checkpoint, and resume from it after a restart.

The original touchHLE-based approach added overhead on New 3DS. Emulator testing yielded an **“impressive” 436 seconds per frame**. I’m switching to a lower-overhead approach and estimate about one month of development.

On December 22, 2026, a fresh-save run in Azahar's New 3DS configuration showed the game engine's headphone prompt and captured non-silent game audio. The run continued loading startup resources while the prompt was visible. The screenshot above is the final frame from that run. Difficulty selection, the opening camera sequence, Chapter 1 controls, and behavior on physical hardware remain unverified.

This repository contains the parts you can build without game data. Synthetic tests cover a subset of GLES commands, pixel layout, font handling, and storage recovery. The game, assets, saves, and translated game code are excluded. The source archives on GitHub cannot run on a console.

<a id="checks"></a>
## 本地检查 / Local checks

需要 Python 3.9+ 和 C11 编译器。Windows 下使用 Visual Studio 的 x64 开发者命令行。脚本在独立临时目录中创建测试文件。

Use Python 3.9+ and a C11 compiler. On Windows, open the Visual Studio x64 Developer Command Prompt. The tests work in a temporary directory.

```sh
python tools/check.py
```

如已安装 devkitARM 和 libctru，可额外检查 ARMv6K 目标编译。将 `arm-none-eabi-gcc` 加入 PATH 并设置 `DEVKITPRO`，或显式传入 `--cc` 与 `--libctru`。

With devkitARM and libctru installed, put `arm-none-eabi-gcc` on PATH and set `DEVKITPRO`, or pass `--cc` and `--libctru`. This step compiles object files only. It does not link or run a game.

```sh
python tools/check.py --arm
```

## 项目说明 / Project notes

本项目由社区独立开发，与 EA 和任天堂无隶属关系。开发中使用了 AI 辅助编写代码、设计测试和整理文档。[主项目的 AI 使用说明](https://github.com/SomJsA/DeadSpaceMobile-Restored#ai-use)

This unofficial project is independent of EA and Nintendo. I use AI to assist with code, tests, and documentation. [How I use AI](https://github.com/SomJsA/DeadSpaceMobile-Restored#ai-use)
