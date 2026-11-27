# DeepStoa
eink device for learner use flash card

## SD application data

Application files live under `/sdcard/.deepstoa/{appname}`. A mounted SD card is
required for saving app data; writes do not fall back to internal FlashDB.

| Application | Content and runtime data |
| --- | --- |
| anki | Deck folders; `.cache` contains TXT source snapshots, `.state` contains indexes, settings and review history |
| todolist | `.state` contains tasks, completed items, timer metadata and settings |
| tovo | `todolist.csv` |
| reader | `books` for TXT/EPUB, `progress`, `epub_progress`, `epub_cache`, `.state` for preferences |
| wallpaper | `images` and `quotes.txt`; wallpaper preferences selected in Settings are in `settings/.state` |
| player | `music` and `.state` for playback state |
| chat | `.state` for conversation indexes and messages |
| mistakebook | `cards.csv` |
| clock | `.state` for alarms and timer preferences |
| settings | `.state` for app preferences |

Legacy FlashDB app values are copied lazily to the corresponding `.state`
directory on first read. FlashDB is retained read-only for migration; deletion
tombstones prevent deleted values from being imported again. Device firmware
metadata, manufacturing calibration and underlying ESP-IDF NVS remain internal.
Factory reset clears SD `.state` files along with legacy user FlashDB, while
preserving source books, music, card folders and CSV files on the SD card.

Place existing books and music into the new `reader/books` and `player/music`
directories, and wallpaper assets into `wallpaper/images`. Existing source
files are not automatically moved or deleted. Old reader caches can be rebuilt;
TXT/EPUB progress has a read-only legacy lookup when books move from `/sdcard/books` with the same relative name. Tovo and
mistakebook retain read-only legacy CSV import paths, with subsequent writes
going to the new application directory.

### Anki folder decks

```text
/sdcard/.deepstoa/anki/
  English/
    vocabulary.txt
    phrases.txt
    Exam/
      Unit1/
        cards.txt
  Mathematics/
    cards.txt
```

Folders are virtual decks, and each TXT file is an independent real deck named
by its filename without the extension. For example, `English/vocabulary.txt`
appears as `English > vocabulary`, separate from `English > phrases`.
Virtual decks contain no cards of their own and aggregate their descendants.
The deck home starts collapsed. Click a folder to expand/collapse it; expanding
a root folder collapses the other roots. Nested folders expand independently
within the selected root. Click a TXT deck to study, or choose Study from a
folder's menu to review its descendants together.
The home count is studied/total: a card counts as studied after its first rating,
including learning and relearning cards. Becoming due again does not reduce this
count. Folder counts aggregate their descendants.
Nested folders form the deck tree; TXT files directly in the Anki root are also
supported. TXT files use UTF-8, one `front|back` card per line; optional stable
IDs use `@id=unique_key front|back`. A UTF-8 BOM is accepted. Hidden entries are
skipped. Review history belongs to each TXT deck independently.

The home `+`, manual create/subdeck/rename/import/remove actions are disabled;
manage source folders on the SD card, then reopen Anki to rescan. Generated
sources keep compact on-disk card offsets and preserve review state on unchanged
or matched cards. Paths identify folders and TXT files, so renaming/moving them creates new
decks. Old manually created catalogs are excluded from this SD-only catalog.
Current limits: 99 decks, folder names shorter than 64 UTF-8 bytes, paths shorter
than 512 bytes, and 1,024 visible entries per scan. Nesting is no longer limited
to three levels. Existing per-deck card/size limits still apply.

Run host storage and Anki regressions with `python tools/tests/test_app_storage.py`.

### Wi-Fi startup and time synchronization

The system Wi-Fi service restores the saved radio switch after storage and the
time service initialize. An enabled radio scans and connects to the strongest
visible saved network that permits automatic connection. A disabled or missing
preference keeps the radio off. Background startup does not require opening
Settings and does not block the launcher. Wi-Fi operations are serialized with
Settings requests. Both Settings and the system control-panel switch save the
same preference, even if Settings is closed before an operation completes.
Obtaining an IP address broadcasts the connection event that starts SNTP;
association alone does not mean the clock is synchronized. Offline startup
without a usable time anchor still requires network or manual time setting
before Anki can schedule reviews.

### E-ink frame submission and refresh ownership

The UI task owns all LVGL objects. Network/time callbacks only notify the UI;
they must not call LVGL or use `lv_async_call` from another task. The display
port collects I1 chunks in a render frame and publishes only at
`lv_display_flush_is_last()`. A full-screen update is never detected by assuming
that one chunk spans the screen.

`system/controller/display_scheduler` owns a bounded mailbox: one immutable
active frame and one replaceable latest desired frame. It compares the complete
target with the last successfully presented frame. Clean requests survive
pending-frame replacement, but never become a persistent FULL mode. Scene
versions cancel obsolete pending pages without interrupting an active hardware
transaction. Rotation and return from gray mode establish a new scene.

`display_panel` owns the generic transaction lifecycle on `epd_flush`;
`display_gdem_backend` is the only production caller of GDEM drawing, reset,
and sleep APIs. Window address configuration,
BUSY completion, and monochrome old/new RAM synchronization form one transaction.
Disjoint windows synchronize the intermediate physical image after each window;
future windows are not prematurely copied into the differential baseline.
Gray planes remain distinct. SPI/BUSY failures invalidate the baseline, retry
the newest complete frame once with recovery, then latch a fault. Ordinary
clock ticks cannot restart an unbounded retry loop; explicit clean/wake can.

The fixed frame pool uses 384,000 bytes of PSRAM: one render plane, two desired,
two active, two presented, and one intermediate panel plane. There is no frame
allocation in normal operation. UI locks protect publication/copy operations,
never SPI or panel BUSY waits. Power requests are asynchronous and share the
same worker. The legacy power-off facade suspends transactions; it does not
claim to disconnect a physical board rail.

The backend descriptor (`display_panel_driver.h`) and board profile
(`display_panel_profile.c`) follow the useful separation in
[FreeInk's PanelDriver](https://github.com/Free-Ink/freeink-sdk/blob/57cd928/libs/display/FreeInkDisplay/src/driver/PanelDriver.h):
driver operations/capabilities are separate from board policy. The native GDEM
backend retains the existing vendor waveform implementation; no FreeInk LUTs,
register values, Arduino shims or runtime dependency are imported. Backends
declare controller identity, geometry, alignment, absolute-gray support,
gray-overlay support, full-fast support and which modes can defer. Incompatible
geometry is rejected because the current compositor layout is intentionally
fixed at 480x800; a descriptor alone cannot port a different geometry.

`display_panel_start()` reports COMPLETE, PENDING or ERROR. PENDING always needs
`display_panel_finish()`, even if BUSY already reads idle. The immutable frame
must survive both calls. Finish waits, seeds the physical baseline and drains
remaining windows before `display_panel_committed()` becomes true. Sleep, reset
and a second start are rejected while a transaction is active. Blocking drivers
can complete inline through the same interface. Cold/wake and gray-to-mono
requests promote to a clean frame; an unavailable fast path also falls back to
clean. Unsupported gray input is rejected before publishing or touching SPI.
SPI/BUSY and backend execution failures invalidate the physical baseline and use
bounded recovery. Invalid/unsupported requests rejected before execution retain
the known physical baseline and do not trigger hardware retries.

`epd_display_request_clean()` marks the next complete UI frame for one clean
refresh. `epd_display_hint_region()` and `epd_display_set_status_area()` describe
stable windows; they never clip or discard other UI changes. Existing
`epd_region_*` helpers use these hints. `epd_display_get_stats()` exposes submitted,
presented, skipped/coalesced frames, physical activations, scene and fault state.
Enable refresh tracing for per-frame plan/completion logs. The stats also report
rejected requests and the last error/transaction phase.
`epd_display_get_panel_info()` reports an immutable capability snapshot with
backend identity and supported, enabled and optically qualified window state.

After stable status/widget hints, compact monochrome changes whose aligned
bounding rectangle occupies at most 1/8 of the panel use one enclosing window.
This keeps a thickening app-icon border or scattered glyph strokes within a
small widget in one activation instead of sequential edge/stroke waveforms.
The enclosing window uses the complete target image, including unchanged pixels;
distant changes retain the existing tile planner and bounded fallback. This
reduces activation count without changing panel waveforms or clean requests.

Todolist and Clock Timer use automatic pixel-diff windows, matching
Pomodoro's UI update policy: neither countdown registers a fixed container hint
or requests CLEAN on Pause. Changed widget values invalidate through LVGL;
static borders are not intentionally included in every countdown update. Pause
still stops UI polling. Initial paint, fault recovery and explicit clean requests
retain their existing clean policy. User hardware testing confirmed that paused
images stopped fading with this automatic-window policy, without forced CLEAN
or deep sleep. Test duration and temperature coverage were not reported; the
broader production qualification requirements below still apply.

Previously, a CLEAN frame on Pause prevented fading in Todolist hardware tests.
The fixed-window path, FAST, and FAST followed by deep sleep still faded.
The last sleep test logged a completed FAST
waveform and sleep command, followed by at least 16 seconds without additional
activations, while the image still faded. The root cause remains unconfirmed;
sleep is not treated as a retention fix for this panel.

The diagnostic API `epd_display_request_fast_sleep()` remains available. It
attaches sleep to the next complete immutable frame and sends the existing
deep-sleep command only after all waveforms and baseline writes finish. Sleep
survives coalescing with status ticks and is cancelled with obsolete pending
scenes. This sleeps the panel, not the MCU or shared power rail. A subsequent
changed frame wakes through reset and CLEAN because sleeping controller RAM is
not trusted. Activation counters update after transaction completion; always
check `in_flight` before interpreting a zero delta as proof of hardware idle.

`CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES` enables bounded window plans and retains the
existing default of enabled. It is a policy switch, not proof of
qualification: RAM-window correctness does not establish optical isolation of
the OTP waveform. Production release requires fixed-lighting tests of 30-minute
paused screens with minute ticks, repeated Start/Pause/navigation/rotation,
gray/mono/sleep transitions, and fault injection. Disabling it falls back to
whole-frame monochrome updates. The conservative full RAM baseline writes can
be optimized only after the exact panel waveform has been qualified.
`CONFIG_DEEPSTOA_EPD_REQUIRE_QUALIFIED_WINDOWS=y` additionally enforces the board
profile's qualification flag. The current profile deliberately marks window and
gray optical qualification as false; enabling this production qualification gate
therefore disables window plans until actual panel tests justify updating the
profile. A backend implementing window writes does not imply optical isolation.

Host checks:

```text
python tools/tests/test_display_scheduler.py
python tools/tests/test_display_panel.py
python tools/tests/test_display_port.py
python tools/tests/test_epd_busy_wait.py
python tools/tests/test_epd_transfer.py
python tools/tests/test_time_tick_dispatch.py
python tools/tests/test_status_bar_dispatch.py
```
