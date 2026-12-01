# English-only SD card samples

## USB SD-card disk (default enabled)

Build from this directory in an ESP-IDF v5.5.3 environment:

```powershell
idf.py -B build-usb build
idf.py -B build-usb -p COM16 flash
```

The existing local SD test/provisioning finishes first. Five seconds later the
firmware closes the `/sdcard` FAT mount and exposes the physical SD card over
native USB GPIO19/GPIO20 as a read/write MSC disk, alongside a CDC serial port
named **DeepStoa SD + Serial**. The old USB Serial/JTAG COM port disappears;
open the newly enumerated CDC COM port to see `t_sd_usb` logs (115200 is fine).
The two controllers share the internal PHY, so the firmware uses a composite
MSC/CDC device rather than attempting to retain Serial/JTAG on the same pins.
See the [Espressif USB device guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/usb_device.html).

`USB power=present/absent/unknown` comes from active-low AW9523 P1.0 with 150 ms
debouncing. `PC enumerated=YES` comes from TinyUSB enumeration, not USB power.
A charging-only cable can show power present without a disk. I2C read failures
report unknown rather than fabricating a disconnect. Status is repeated every
five seconds so a freshly opened serial terminal can see it.

The host owns the SD card for the rest of this boot, including after eject or
unplug. There is no local FAT access or automatic remount during USB operation.
Use the computer's eject/safely-remove action before unplugging or resetting.
The export code never formats the card. Existing Anki/wallpaper provisioning
behavior above still runs before export; disable `DeepStoa SD test -> Expose SD
card as a USB disk after local tests` in menuconfig to use only that behavior.

To flash another image if the CDC port cannot reset into download mode: hold
BOOT, press/release RESET, then release BOOT and use the ROM download COM port.
Neither this feature nor the test changes the production application's USB mode.

Host regression test (USB/SD hardware mocked; real enumeration is separate):

```powershell
python test_usb_sd.py
```

Hardware validation: Windows enumerated the 31,264,289,280-byte card as a FAT32
removable disk and created a separate CDC port. A new 1 MiB random test file was
written with write-through + filesystem flush, read back with matching SHA256,
then deleted successfully. This verifies USB enumeration and host read/write;
physical cable removal/reinsertion and host safe-eject are still manual checks.

## Wallpaper provisioning mode

To write prepared 480x800 PNGs into the **physical device SD card**, use:

```powershell
idf.py -B build-wallpaper -DT_SD_WRITE_WALLPAPER=ON '-DT_SD_WALLPAPER_DIR=D:/Codes/DeepStoa/debug/t_show_png/build/sdcard/.deepstoa/wallpaper/images' build
idf.py -B build-wallpaper -p COM16 flash monitor
```

This mode embeds `wallpaper01.png` through `wallpaper03.png` into a temporary
writer firmware and saves them as `sample_wallpaper01.png` through
`sample_wallpaper03.png` at `/sdcard/.deepstoa/wallpaper/images`. It checks the PNG
dimensions and reads back every byte after writing. Existing identical files
are verified; differing files are preserved and cause a reported failure.
Writes use a RAM staging buffer rather than passing memory-mapped flash data
directly to FATFS/SDMMC; the physical-card readback caught corruption with the
direct flash-buffer path on this board.
It does not provision or migrate Anki data. After `PHYSICAL SD READY: 3/3`, flash
`debug/t_show_png` to test reading and displaying the SD files without embedded
images. The host build folder is only an input staging folder, not the SD card.

## Anki provisioning (default)

Flash `debug/t_sd` to provision the SD card in the device. Existing files are kept.
Sample source text is stored in `anki_samples.json`; the build embeds it in the
test image. The `/sdcard/.deepstoa/anki` directory exists only on the mounted
device SD card, never as a directory in this repository. All sample paths and card contents use
ASCII characters so they work without Chinese fonts.

7 TXT decks, 24 cards, and 7 virtual folder decks:

```text
Quick Start                         3
English                            10
  Vocabulary                        4
  Phrases                           3
  Exams                             3
    CET4                            3
      Vocabulary                    3
Mathematics                         3
  Basics                            3
    Formulas                        3
Computing                           8
  Basics                            4
  Networking                        4
    Basics                          4
```

Counts include descendant cards. Each TXT is independent. Samples exercise
root files, nested folders, sibling TXT files, repeated deck names in different
folders, stable card IDs, and a multiline card back.

The provisioning image verifies new files by reading them back. Unchanged old
Chinese samples are moved to `.deepstoa/anki/.sample_backup_zh` (excluded from
scanning); modified old files are retained. Review state is not deleted. Moving
to English filenames creates new deck identities. Flash the main application
after provisioning to run Anki.
