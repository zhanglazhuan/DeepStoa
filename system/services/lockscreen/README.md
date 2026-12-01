# Lock screen

System-owned service initialized after the launcher. It does not use the older,
uninitialized `apps/wallpaper` prototype or LCD sleep monitor.

- Settings > General > Wallpaper selects Default, Datetime or Slideshow.
- `Lock screen now` enters immediately after the finger is released.
- Settings > Battery > Auto Sleep controls idle entry (default 15 minutes).
- Locking disables the LVGL touch device/read timer and sends FT6336 hibernation.
  Touching the screen cannot unlock or trigger an underlying application/gesture.
- Development builds unlock only with BOOT (GPIO0, active low). Disable
  `CONFIG_DEEPSTOA_WAKE_USE_BOOT` under `DeepStoa power` in menuconfig for the
  production power key (GPIO47, active high). This also switches deep-sleep wake.
- Key GPIO edges restart a 50 ms one-shot debounce timer; a generation-tagged
  queue carries a press to the UI thread. There is no periodic key GPIO polling.
  A key already held when locking must be released before a new press unlocks.
- Unlock resets only the touch controller through AW9523 P1.3, waits for startup,
  restores its active settings and resumes LVGL input. The first held-finger
  sequence is discarded until release. Failed restore keeps the lock in place;
  press the wake key again to retry. The shared bus/expander is never reset.
- Slideshow reads the selected directory directly, not recursively. It supports
  PNG/JPEG (`.png`, `.jpg`, `.jpeg`, case insensitive), up to 256 candidates and
  the image_loader limits (4 MiB files, 800 pixels per axis). Images must match
  the current logical display size: normally 480 x 800, or 800 x 480 landscape.
- Sequential order sorts filenames; Random shuffles and avoids immediately
  repeating the last filename when multiple candidates are available. Bad or
  incorrectly sized files are skipped. If none are usable, a message appears.
- Changes to mode, folder, frequency and order save immediately. Reboot restores
  the same `cfg_wp`/`cfg_bat` blobs used by Settings; the storage layout is kept.

A 100 ms LVGL timer receives worker results and checks monotonic deadlines; it
does not refresh the display at that rate. Only changed scenes/images/clock
minutes invalidate content. Slides use the display controller's clean waveform
request and monochrome ordered dithering, without bypassing the display worker.
This is an idle screen while the MCU remains running, not MCU deep sleep.

Settings directly passes a copied preference snapshot to the service on the UI
thread. There is no configuration event or repeated SD read; persisted settings
are restored once during service initialization. The decoder task starts lazily
on the first slideshow, reads the SD card and
decodes in PSRAM, then sends its result through a queue. It never touches LVGL or
fires the synchronous application event bus from a background task. All LVGL
operations happen on the UI thread. Generation numbers discard late results
after wake/config changes; the UI owns displayed image memory and releases it
after detaching the image and invalidating its cache.

USB drive export blocks lock-screen entry, rejects new SD operations and drains
existing handles. Active image decoding may finish but its result is discarded.
Alarm/timer/pomodoro or low-battery notifications may cover the wallpaper, but
never unlock it or restore touch automatically. Press the wake key first to
operate notification buttons. Slideshow and clock updates keep touch asleep.
The low-battery shutdown gate remains independent: BOOT cannot bypass it.

Validation:

```
python tools/tests/test_lockscreen_images.py
python tools/tests/test_lockscreen_wake.py
python debug/t_show_png/tests/run_host_tests.py
idf.py build
```

Physical screen interaction and long interval timing need validation on hardware.
