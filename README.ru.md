<h1 align="center">Windows CE для PlayStation 2</h1>

<p align="center">
  <b>Windows CE 3.0 работает прямо на PlayStation 2 — на настоящей приставке.</b><br>
  Никакой эмуляции: ядро Windows CE выполняет сам процессор Emotion Engine.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-PlayStation%202-003791" alt="Платформа: PlayStation 2">
  <img src="https://img.shields.io/badge/OS-Windows%20CE%203.0-0078D6" alt="ОС: Windows CE 3.0">
  <img src="https://img.shields.io/badge/CPU-MIPS%20R5900-555555" alt="Процессор: MIPS R5900">
  <img src="https://img.shields.io/badge/real%20hardware-SCPH--90008-2ea44f" alt="Работает на SCPH-90008">
  <img src="https://img.shields.io/badge/license-MIT-blue" alt="Лицензия: MIT">
</p>

<p align="center">
  <img src="docs/iris-desktop.png" width="640" alt="Рабочий стол Windows CE 3.0 на PlayStation 2">
</p>

<p align="center"><a href="README.md">English</a> · <a href="docs/BUILD.ru.md">Как собрать</a> · <a href="docs/STORY.ru.md">История проекта</a></p>

---

## Что работает

| | |
|---|---|
| ✅ | Рабочий стол Explorer, меню «Пуск», Internet Explorer (без сети) |
| ✅ | DualShock 2 вместо мыши и клавиатуры, экранная клавиатура |
| ✅ | Звук через SPU2 (`waveOut`, 48 кГц стерео) |
| ✅ | 640×512 PAL / 640×448 NTSC, 16 бит |
| ✅ | Текстовая консоль ядра на телевизоре, отчёты о сбоях |
| ✅ | Загрузка с флешки, CD-R / DVD-R (модчип), карты памяти |
| ✅ | **Проверено на настоящей SCPH-90008** (флешка, uLaunchELF) и в эмуляторе Iris |
| 🚧 | Сеть, USB-устройства внутри Windows CE |
| 🚧 | Порт Windows CE .NET 4.2: загружается на приставке, звук пока молчит (в репозиторий пока не входит) |

## Скриншоты

<table>
  <tr>
    <td align="center"><img src="docs/iris-pad-startmenu.png" width="280"><br>Меню «Пуск»</td>
    <td align="center"><img src="docs/iris-pad-mycomputer.png" width="280"><br>My Computer</td>
    <td align="center"><img src="docs/iris-pad-keyboard.png" width="280"><br>Экранная клавиатура (L3)</td>
  </tr>
  <tr>
    <td align="center"><img src="docs/iris-cop0-explorer.png" width="280"><br>Проводник</td>
    <td align="center"><img src="docs/iris-cop0-cmd.png" width="280"><br>Командная строка</td>
    <td align="center"><img src="docs/iris-debug-console.png" width="280"><br>Консоль ядра (L3+R3)</td>
  </tr>
</table>

## Управление

| Кнопка | Действие |
|---|---|
| Левый стик | курсор |
| × / ○ | левая / правая кнопка мыши |
| □ / △ | Enter / Esc |
| START | меню «Пуск» |
| SELECT | Alt+Tab |
| L1 / R1 · L2 / R2 | Shift+Tab / Tab · Page Up / Page Down |
| D-pad | стрелки |
| L3 | экранная клавиатура |
| L3+R3 | консоль ядра ↔ рабочий стол |

Пока работает загрузчик: держите **△**, чтобы запустить без звука, или **SELECT**, чтобы консоль
осталась на экране.

## Как попробовать

> **В репозитории нет кода и файлов Microsoft.** Образ Windows CE (`NK.BIN`) собирается вашим
> собственным Microsoft Windows CE 3.0 Platform Builder и содержит код Microsoft, поэтому здесь
> он не раздаётся.

1. **Соберите** образ по пошаговой инструкции с нуля: [`docs/BUILD.ru.md`](docs/BUILD.ru.md).
   Коротко: виртуалка с Windows 2000 и Platform Builder 3.0, тулчейн ps2dev в WSL, затем
   `build.cmd` и `pb-build.cmd full`.
2. **Запустите на PS2**: `copy-to-usb.cmd E:` и `mass:/PS2CE/ceboot.elf` из uLaunchELF,
   или запишите `PS2CE.bin`/`.cue` (CD-R) либо `PS2CE.iso` (DVD-R) для модчипа.
3. **Или в эмуляторе [Iris](https://github.com/allkern/iris)**: `run-iris.cmd` с вашим дампом BIOS.
   PCSX2 не эмулирует TLB процессора EE и запустить систему не может.

## Как это устроено

<details>
<summary>Коротко</summary>

- **`ceboot/`** — загрузчик на ps2sdk. Находит `NK.BIN` рядом с собой, на `cdrom0:`, `mc0:`,
  `mass:` или `host:`, загружает записи BIN-файла Platform Builder в память, запускает модули
  геймпада и звука на IOP и передаёт управление ядру.
- **IOP продолжает работать на Windows CE**, хотя у неё нет SIF RPC: PADMAN сам пишет состояние
  геймпада в память EE по DMA, а модуль `iop/ps2snd` играет кольцо PCM через ядро 1 SPU2 и так же
  сообщает о себе. Ядро только читает и пишет память.
- **`bsp/PS2/`** — пакет поддержки платформы для Platform Builder 3.0. Образ собирается из
  библиотек MIPS **R4100**; OAL при загрузке приспосабливает ядро к R5900 (единицы кадров и
  PageMask в TLB, вектор прерываний R5900, операции кэша, таймер EE как тик 1 мс) и управляет GS,
  геймпадом и звуком. Драйверы: `ddi_ps2.dll` (экран), `ps2wave.dll` (звук), `ps2pad.exe`
  (геймпад как мышь и клавиатура).
- **`tools/r5900fix.py`** переписывает каждый цикл, на котором может ошибиться R5900, и ставит в
  ядро `sync.p` после записей в COP0; **`tools/r5900verify.py`** проверяет, что в готовом `NK.BIN`
  действительно пропатченные модули. Эмулятор разницы не заметит, а настоящая приставка — да.

Подробный журнал разработки: [`docs/DEVELOPMENT.ru.md`](docs/DEVELOPMENT.ru.md).
</details>

## Благодарности

- [ps2dev / ps2sdk](https://github.com/ps2dev/ps2sdk) — тулчейн, библиотеки загрузчика, модули IOP,
  шрифт консоли.
- [Iris](https://github.com/allkern/iris) — эмулятор, без которого до запуска на железе не дошло бы.
- [Freedoom](https://freedoom.github.io/) — звук двери в тесте звука.

Windows, Windows CE и Platform Builder — товарные знаки Microsoft Corporation. PlayStation —
товарный знак Sony Interactive Entertainment. Проект с ними не связан.

## Лицензия

Код PS2CE — под [лицензией MIT](LICENSE). Сторонние части — под своими лицензиями:
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
