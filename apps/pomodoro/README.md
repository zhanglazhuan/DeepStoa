# Pomodoro

The MVC application uses the shared LVGL page and bottom-sheet widgets.
The top-right menu contains Settings and Cancel. Settings adjusts focus and
break durations from 1 to 180 minutes, defaulting to 25 and 5 minutes.
Each adjustment automatically persists both values in NVS. Saving updates an idle
timer immediately and preserves an active or paused session's remaining time.
After completion, Start break / Start focus begins the next phase manually.
`system/services/pomodoro_service` owns monotonic timing, so closing the page does not
stop a running session. Completion uses a separate global event and alert,
without changing the Clock application's countdown timer. Reopening the app
shows the current state; reset returns to a fresh focus session.

The original hardware page is archived under `archive/lxj_pomodoro/legacy`.
