# English-only SD card samples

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
