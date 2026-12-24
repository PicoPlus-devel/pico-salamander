# pico-salamander

**v0.5.1** adds support for the PicoPocket and PicoPocket Royale handhelds.

An emulator of the arcade games Salamander and Lifeforce (Konami, 1986) for RP2350 boards with HDMI output. Besides HDMI, LCD screens are supported, starting with the Fruit Jam Touch Deck and the PicoPocket handhelds.

# General Info

[Binaries for each configuration are at the end of this page](#downloads___).

[See the readme for the supported boards, the game data and the controls](https://github.com/PicoPlus-devel/pico-salamander#readme)

> [!IMPORTANT]
> An **RP2350** board with HSTX video output or an LCD is required: the Adafruit Fruit Jam, a Pimoroni Pico Plus 2 or Raspberry Pi Pico 2, the Murmulator M2, the Adafruit Feather RP2350 with HSTX port, the Olimex RP2040-PICO-PC with a Pico 2, the Pico Computer 3, the PCB for the Waveshare RP2350-PiZero or the PicoPocket handhelds with a Pico 2. PSRAM is optional. The original RP2040 (Pico 1) is not supported.

# Changelog

## v0.5.1

- **PicoPocket and PicoPocket Royale.** The games now run on these handhelds with a Raspberry Pi Pico 2, with their own display, buttons and speaker, standalone or started from pico-bootLoader. A game is copied into the handheld's flash the first time it starts. As on a NES controller, the separate missile button of Lifeforce (Japan) is not available. See [PicoPocket and PicoPocket Royale](https://github.com/PicoPlus-devel/pico-salamander#picopocket-and-picopocket-royale) in the readme.

## v0.5

- **Faster startup.** Unzipped ROM files on the SD card, as updateAll installs them, are no longer read in full at startup, so the list of games appears sooner.
- The game now runs on an Adafruit Fruit Jam with the [Fruit Jam Touch Deck 2.8"](https://www.adafruit.com/product/6562) display instead of a monitor, with sound from the speaker or the headphone jack of the Fruit Jam. See [Fruit Jam Touch Deck](https://github.com/PicoPlus-devel/pico-salamander#fruit-jam-touch-deck) in the readme.
- A USB controller that briefly stopped responding stayed unresponsive until it was plugged in again. It now recovers by itself.
- **Button layout.** All versions of both games now use the same buttons: a NES controller shoots with B and takes the power-up with A. Before, Salamander and the US Lifeforce had shoot and power-up the other way round from Lifeforce (Japan) and from the readme, and rapid fire repeated the power-up there. Controllers with four face buttons follow the new *Button Layout* setting, as in pico-infonesPlus. NES, the default, shoots with the bottom button and takes the power-up with the right one. SNES shoots with Y, takes the power-up with B and uses A for the missile in Lifeforce (Japan), which has a third button. Rapid fire follows the shoot button and is now called *Rapid Fire on B*.
- **Volume.** *Fruit Jam Volume Control* in the settings menu is now called *Volume* and also sets the level of the Feather RP2350 with the TLV320DAC3100 and the audio jack of the Olimex RP2040-PICO-PC. A short tune plays while it is selected, so you can hear the level.
- **Game list.** The game played last no longer starts by itself after ten seconds: the list waits until you choose a game.

## previous changes

See [HISTORY.md](https://github.com/PicoPlus-devel/pico-salamander/blob/main/HISTORY.md)

<a name="downloads___"></a>
## Downloads by configuration

The ROM set installer for Windows: [updateAll.exe](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/updateAll.exe)

Binaries for each configuration are listed below. Only RP2350-based boards with HSTX video output or an LCD are supported.

Wiring and assembly are the same as for the NES emulator; see the [pico-infonesPlus documentation](https://github.com/PicoPlus-devel/pico-infonesPlus#setup) for the RP2350 boards listed below.

### Standalone boards

| Board | Binary |
|:--|:--|
| Adafruit Fruit Jam | [picoSalamander_AdafruitFruitJam_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitFruitJam_arm_piousb.uf2) |
| Adafruit Fruit Jam with the Fruit Jam Touch Deck | [picoSalamander_AdafruitFruitJamTouchDeck_arm_piousb.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_AdafruitFruitJamTouchDeck_arm_piousb.uf2) |
| PicoPocket and PicoPocket Royale with a Pico 2 | [picoSalamander_PicoPocket_arm.uf2](https://github.com/PicoPlus-devel/pico-salamander/releases/latest/download/picoSalamander_PicoPocket_arm.uf2) |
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
