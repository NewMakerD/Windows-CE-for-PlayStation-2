# PS2CE — Windows CE 3.0 на PlayStation 2

Windows CE 3.0, которая работает прямо на процессоре PlayStation 2 (Emotion Engine,
MIPS R5900), без эмуляции: рабочий стол Explorer, Internet Explorer, DualShock 2 вместо
мыши и клавиатуры, экранная клавиатура и звук через SPU2.

Запускается на настоящей **SCPH-90008** (PAL slim, модчип) с флешки через uLaunchELF,
а также в эмуляторе [Iris](https://github.com/allkern/iris).

![Рабочий стол Windows CE 3.0 на PlayStation 2 (Iris)](docs/iris-desktop.png)

> **В репозитории нет кода и файлов Microsoft.** Здесь только порт: загрузчик, пакет
> поддержки платформы (OAL и драйверы), модуль звука для IOP и инструменты. Чтобы собрать
> образ системы, нужен свой лицензионный Microsoft Windows CE 3.0 Platform Builder.
> Получившийся `NK.BIN` содержит код Microsoft — не выкладывайте его.

## Что работает

| Что | Состояние |
|---|---|
| Ядро, планировщик, процессы, память (MMU R5900 с ядром R4100) | работает |
| Экран 640×512 PAL / 640×448 NTSC, 16 бит | работает |
| GWES, рабочий стол Explorer, Internet Explorer (без сети) | работает |
| DualShock 2 как мышь и клавиатура, экранная клавиатура | работает |
| Звук `waveOut` через SPU2 (свой модуль IOP), 48 кГц стерео | работает |
| Текстовая консоль ядра на телевизоре, отчёты о сбоях | работает |
| Загрузка с флешки, CD-R/DVD-R (модчип), карты памяти, `host:` | работает (флешка проверена на железе) |
| Ошибка коротких циклов R5900 и хазарды COP0 (патч модулей) | сделано |
| Живая SCPH-90008 | рабочий стол, геймпад и звук работают |
| Сеть, USB-устройства внутри Windows CE, файлы на карте памяти | пока нет |

Порт Windows CE .NET 4.2 тоже загружается на приставке (звук там пока молчит); в этот
репозиторий он пока не входит.

## Управление

| Кнопка | Действие |
|---|---|
| Левый стик (D-pad в цифровом режиме) | курсор |
| × / ○ | левая / правая кнопка мыши |
| □ / △ | Enter / Esc |
| START | меню «Пуск» |
| SELECT | Alt+Tab |
| L1 / R1, L2 / R2 | Shift+Tab / Tab, Page Up / Page Down |
| D-pad (аналоговый режим) | стрелки |
| L3 | экранная клавиатура |
| L3+R3 | консоль ядра ↔ рабочий стол |

Пока работает загрузчик: держите **△**, чтобы запустить без звука, **SELECT** — чтобы
консоль осталась на экране.

## Сборка

**Пошаговая инструкция с нуля: [`docs/BUILD.ru.md`](docs/BUILD.ru.md).** Коротко, нужны:

- виртуальная машина Windows 2000 (VMware Workstation, `vmrun`) с **Platform Builder 3.0**
  и библиотеками MIPS R4100 в `C:\WINCE300`;
- **ps2dev и ps2sdk** (скрипты вызывают их в WSL Ubuntu через `~/.ps2dev-env.sh`);
- **Python 3**.

```
build.cmd                  rem ceboot.elf и PS2SND.IRX в out\
pb-build.cmd full          rem образ IESAMPLE в ВМ -> out\ce\NK.BIN, PS2CE.iso, PS2CE.bin/.cue
```

`pb-build.cmd` копирует `bsp\PS2` в ВМ (`C:\WINCE300\PLATFORM\PS2`), берёт две заглушки
GWES (`battery.c`, `nleddrv.cpp`) из образца CEPC вашего Platform Builder, собирает образ,
патчит модули под R5900, пересобирает образ из них и проверяет его `r5900verify.py`
(отчёт `out\ce\r5900verify.txt`).

## Запуск

**PS2 с флешки:** флешка FAT32 с разметкой MBR, затем `copy-to-usb.cmd E:` и запуск
`mass:/PS2CE/ceboot.elf` из uLaunchELF / wLaunchELF. Чтение 10 МБ по USB 1.1 занимает
10–20 секунд.

**PS2 с болванки (модчип):** `out\ce\PS2CE.bin`/`.cue` на CD-R (Mode 2) или
`out\ce\PS2CE.iso` на DVD-R.

**Эмулятор Iris:** `run-iris.cmd` (`host`, `disc`, `cd` или `usb`); переменные `IRIS` и
`PS2_BIOS` — путь к эмулятору и к вашему дампу BIOS. PCSX2 не эмулирует TLB процессора EE
и останавливается на первом промахе TLB.

## Подробности

- [`docs/DEVELOPMENT.ru.md`](docs/DEVELOPMENT.ru.md) — как устроен порт и какие проблемы
  решались: MMU R5900 под ядром R4100, графика через GS, геймпад и звук через IOP без SIF RPC,
  патч коротких циклов и хазардов COP0.
- [`docs/STORY.ru.md`](docs/STORY.ru.md) — история проекта.

## Благодарности

- [ps2dev / ps2sdk](https://github.com/ps2dev/ps2sdk) — тулчейн, библиотеки загрузчика,
  модули IOP, шрифт консоли.
- [Iris](https://github.com/allkern/iris) — эмулятор, без которого до запуска на железе
  не дошло бы.
- [Freedoom](https://freedoom.github.io/) — звук двери в тесте звука.
- Проект сделан с помощью ИИ-ассистента.

Windows, Windows CE и Platform Builder — товарные знаки Microsoft Corporation.
PlayStation — товарный знак Sony Interactive Entertainment. Проект с ними не связан.

## Лицензия

Код PS2CE — под [лицензией MIT](LICENSE). Сторонние части — под своими лицензиями:
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
