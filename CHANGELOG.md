# pico-salamander

**v0.5** adds support for the Adafruit Fruit Jam Touch Deck, gives all versions of both games the same buttons with a new *Button Layout* setting, extends the volume setting to more boards, and lets USB controllers recover by themselves when they briefly stop responding.

An emulator of the arcade games Salamander and Lifeforce (Konami, 1986) for RP2350 boards with HDMI output. Besides HDMI, LCD screens are supported, starting with the Fruit Jam Touch Deck.

# General Info

[Binaries for each configuration are at the end of this page](#downloads___).

[See the readme for the supported boards, the game data and the controls](https://github.com/PicoPlus-devel/pico-salamander#readme)

> [!IMPORTANT]
> An **RP2350** board with HSTX video output is required: the Adafruit Fruit Jam, a Pimoroni Pico Plus 2 or Raspberry Pi Pico 2, the Murmulator M2, the Adafruit Feather RP2350 with HSTX port, the Olimex RP2040-PICO-PC with a Pico 2, the Pico Computer 3 or the PCB for the Waveshare RP2350-PiZero. PSRAM is optional. The original RP2040 (Pico 1) is not supported.

# Changelog

## v0.5

- **Faster startup.** Unzipped ROM files on the SD card, as updateAll installs them, are no longer read in full at startup, so the list of games appears sooner.
- The game now runs on an Adafruit Fruit Jam with the [Fruit Jam Touch Deck 2.8"](https://www.adafruit.com/product/6562) display instead of a monitor, with sound from the speaker or the headphone jack of the Fruit Jam. See [Fruit Jam Touch Deck](https://github.com/PicoPlus-devel/pico-salamander#fruit-jam-touch-deck) in the readme.
- A USB controller that briefly stopped responding stayed unresponsive until it was plugged in again. It now recovers by itself.
- **Button layout.** All versions of both games now use the same buttons: a NES controller shoots with B and takes the power-up with A. Before, Salamander and the US Lifeforce had shoot and power-up the other way round from Lifeforce (Japan) and from the readme, and rapid fire repeated the power-up there. Controllers with four face buttons follow the new *Button Layout* setting, as in pico-infonesPlus. NES, the default, shoots with the bottom button and takes the power-up with the right one. SNES shoots with Y, takes the power-up with B and uses A for the missile in Lifeforce (Japan), which has a third button. Rapid fire follows the shoot button and is now called *Rapid Fire on B*.
- **Volume.** *Fruit Jam Volume Control* in the settings menu is now called *Volume* and also sets the level of the Feather RP2350 with the TLV320DAC3100 and the audio jack of the Olimex RP2040-PICO-PC. A short tune plays while it is selected, so you can hear the level.
- **Game list.** The game played last no longer starts by itself after ten seconds: the list waits until you choose a game.

## v0.4.1

- The settings menu now marks SAVE with an asterisk when a DIP switch is changed, as it does for the other settings.

## v0.4

- **Game carousel.** With both games on the SD card, the menu at start-up now shows the title screen of each game, with its name next to it. When pico-bootLoader's attract mode starts the game, the carousel first moves to the one it picked (*Salamander* or *Lifeforce*).
- Includes the changes of v0.3_bl below, which so far were only in pico-bootLoader's SD-card archive.

## v0.3_bl

This version is built for [pico-bootLoader](https://github.com/PicoPlus-devel/pico-bootLoader) only, and is included in its SD-card archive. It has no release of its own: without pico-bootLoader, keep using v0.3.

- **Attract mode.** pico-bootLoader's new attract mode can now start the game with a random one of the sets on the card (*Salamander* or *Lifeforce*). Press any button to play yourself.
- Built with Pico SDK 2.3.1. This leaves a little more memory free, about 4.4 KB.

## v0.3

- The DIP switches can now be changed in the settings menu: coins per credit, lives, difficulty, demo sounds and more. The game's own test screens are there too, as *Service mode*. Saving a change restarts the game.
- The DIP switch settings and the game chosen last are kept in `/SAVES/SALAMANDER` on the SD card. After the update, the menu that chooses the game starts on the first game once.
- The game now runs on the [Pico Computer 3](https://github.com/UKTailwind/Pico-Computer-3): HDMI, sound through HDMI or the audio jack, USB controllers, PSRAM, and NES or SNES controllers and a Wii Classic controller on the I/O header. The pin assignment may still change. See [Pico Computer 3](https://github.com/PicoPlus-devel/pico-infonesPlus#pico-computer-3) in the pico-infonesPlus readme. Thanks to javavi.
- The game now runs on a PCB for the Waveshare RP2350-PiZero, designed by szuping: HDMI, sound through HDMI or the audio jack, a USB controller on the PIO-USB port, NES and SNES controller ports, and a socket for an ESP32 module that connects Bluetooth controllers through [BlueRetro](https://github.com/darthcloud/blueretro). The PCB design is not yet available. See [PCB with Waveshare RP2350-PiZero](https://github.com/PicoPlus-devel/pico-infonesPlus#pcb-with-waveshare-rp2350-pizero) in the pico-infonesPlus readme. **Known issue:** on this board, some TVs and monitors lose the picture for a few seconds at a time during play; others show it without interruption. This is a limitation of the RP2350-PiZero at 384 MHz, the clock the game needs.
- NES and SNES controllers on the controller ports are now read with the same timing as a real console, on all boards. Thanks to javavi.
- Under pico-bootLoader, the settings menu entry that goes back to the bootloader is now called **Return to boot loader**.
- Fixed: on boards with HSTX video, with *Display Mode* set to DVI, the picture could randomly drop out, and now and then a single line was shown shifted to the right for one frame.
- Pico Computer 3 (updated 15 November 2026): the NES and SNES controllers on the I/O header moved to other pins. See [Pico Computer 3](https://github.com/PicoPlus-devel/pico-infonesPlus#pico-computer-3) in the pico-infonesPlus readme for the new pins, and download `picoSalamander_PicoComputer3_arm.uf2` again.

## v0.2

- Boards without PSRAM can now play, such as the Raspberry Pi Pico 2. The first time a game starts, it is copied into the flash memory of the board, which takes a few seconds. After that it also starts without the SD card.
- New setting *Disable PSRAM*, for testing this on a board that has PSRAM. Saving a change restarts the board.

## v0.1

Initial release.

- Salamander and Lifeforce with sound. With both ROM sets on the card, a menu at start-up chooses the game.
- The game ROMs are not included. Copy MAME's `salamand.zip` to `/roms/arcade/SALAMAND` and `lifefrce.zip` to `/roms/arcade/LIFEFRCE` on the SD card, as they are or unzipped. The D, J and Tecfri versions of Salamander and the US and Japanese versions of Lifeforce all play. Missing files are named on screen.
- Two players can play at the same time, the second on a second controller.
- The board runs at 384 MHz.
- With a USB keyboard, Enter selects and Esc goes back in the menus.
- Can be started from pico-bootLoader, where it appears in the Arcade category.
- The release includes updateAll.exe, which installs the ROM sets on the SD card from a Windows computer. The readme explains how to use it.

<a name="downloads___"></a>
## Downloads by configuration

The ROM set installer for Windows: [updateAll.exe](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/updateAll.exe)

Binaries for each configuration are listed below. Only RP2350-based boards with HSTX video output are supported.

Wiring and assembly are the same as for the NES emulator; see the [pico-infonesPlus documentation](https://github.com/PicoPlus-devel/pico-infonesPlus#setup) for the RP2350 boards listed below.

### Standalone boards

| Board | Binary |
|:--|:--|
| Adafruit Fruit Jam | [picoSalamander_AdafruitFruitJam_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitFruitJam_arm_piousb.uf2) |
| Adafruit Fruit Jam with the Fruit Jam Touch Deck | [picoSalamander_AdafruitFruitJamTouchDeck_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitFruitJamTouchDeck_arm_piousb.uf2) |
| Adafruit Feather RP2350 with TLV320DAC3100 | [picoSalamander_AdafruitFeatherRP2350_TLV320DAC3100_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitFeatherRP2350_TLV320DAC3100_arm_piousb.uf2) |

### Breadboard

| Board | Binary |
|:--|:--|
| Pimoroni Pico Plus 2 or Raspberry Pi Pico 2 | [picoSalamander_AdafruitDVISD_pico2_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitDVISD_pico2_arm.uf2) |

### PicoNES PCB (PCB required)

| Board | Binary |
|:--|:--|
| Pimoroni Pico Plus 2 or Raspberry Pi Pico 2 | [picoSalamander_AdafruitDVISD_pico2_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitDVISD_pico2_arm.uf2) |

PCB: [pico_nesPCB_v2.6.zip](https://github.com/PicoPlus-devel/pico-infonesPlus/releases/latest/download/pico_nesPCB_v2.6.zip). [Readme](https://github.com/PicoPlus-devel/pico-infonesPlus#pcb-with-raspberry-pi-pico-or-pico-2-and-pimoroni-pico-plus-2)

3D-printed case: [thingiverse.com/thing:6689537](https://www.thingiverse.com/thing:6689537). When the board is fitted on male headers, use the latest top cover; the older covers assume a Pico soldered flat and leave no room for the USB cable.

### Murmulator M2

| Board | Binary |
|:--|:--|
| Murmulator M2 | [picoSalamander_MurmulatorM2_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_MurmulatorM2_arm.uf2) |

### Olimex RP2040-PICO-PC

| Board | Binary |
|:--|:--|
| Olimex RP2040-PICO-PC with a Pimoroni Pico Plus 2 or Raspberry Pi Pico 2 | [picoSalamander_OlimexPicoPC_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_OlimexPicoPC_arm.uf2) |

### Pico Computer 3

For more info about the Pico Computer 3 see https://github.com/UKTailwind/Pico-Computer-3

| Board | Binary |
|:--|:--|
| Pico Computer 3 (PC3) | [picoSalamander_PicoComputer3_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_PicoComputer3_arm.uf2) |

### PCB Waveshare RP2350-PiZero

For more info about this PCB, designed by Liu Szuping, see [PCB with Waveshare RP2350-PiZero](https://github.com/PicoPlus-devel/pico-infonesPlus#pcb-with-waveshare-rp2350-pizero). The PCB design is not yet available.

| Board | Binary |
|:--|:--|
| Waveshare RP2350-PiZero (*) | [picoSalamander_WaveShareRP2350PiZeroLiuPCB_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_WaveShareRP2350PiZeroLiuPCB_arm_piousb.uf2) |

This binary is only for the RP2350-PiZero on this PCB.

(*) If you fitted this board with PSRAM and it has a non-Winbond flash chip, apply the [flash_config fix](https://github.com/PicoPlus-devel/pico-infonesPlus#psram-with-a-non-winbond-flash-chip) before flashing the emulator.
