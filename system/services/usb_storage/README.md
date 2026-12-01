# SD card USB drive

Settings > Storage shows the USB drive switch after USB power is detected
through AW9523 P1.0 (active low). Connecting a cable never exports automatically.
Enabling requires confirmation of the effects on SD-backed applications.

The service stops playback, blocks new SD file operations, drains existing
handles, unmounts FAT, and exports the card through TinyUSB MSC with CDC serial.
The card is never formatted. A modal screen prevents application changes during
export. OTA operations and unconfirmed trial firmware block activation.

Safely eject the drive on the computer before turning the switch off or
unplugging. The device drains USB operations and restarts to reload PC edits.
No BOOT button is needed for this normal workflow. BOOT + RESET is only a
development recovery method for entering the ROM flashing loader.

I2C read errors are treated as unknown USB status, not cable removal. Failed
activation restores local SD access where possible; failed remount keeps access
blocked and presents a restart action.

Host tests:

```
python tools/tests/test_sd_access_guard.py
python tools/tests/test_usb_storage.py
```

These cover file ownership, handle draining, manual activation, failed setup,
recovery, uncertain cable state, deferred USB writes, restart and OTA exclusion.
Physical enumeration and read/write verification must also be performed on the
board; the original transport was verified in debug/t_sd.
