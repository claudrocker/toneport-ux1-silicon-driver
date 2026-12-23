# Listening notes

What the user heard on headphones plugged into the UX1 "Phones" output. These observations cannot be read from the run reports.

| Date | Run | Setup | Heard |
|---|---|---|---|
| 2026-12-22 | `p3-alt2-both-30dbfs` | 440 Hz, −30 dBFS, both channels | The tone, in both ears |
| 2026-12-22 | `p4-alt1..4-monitoring` | Guitar played into the instrument input during all four runs; 440 Hz at −60 dBFS on the output | No guitar at any alternate setting |
| 2026-12-22 | `p3-alt2-left`, then `p3-alt2-right` | 440 Hz, −30 dBFS, one channel at a time; the user was not told which side came first | First tone in the left ear, second in the right ear, both the same steady tone |
| 2026-12-22 | `p3-alt2-wav` | Mono 44.1 kHz/16-bit WAV of synthesized speech, −12 dB | The spoken message, in both ears; no defects mentioned |

## Live monitoring through IOKit (`add-iokit-latency-probe`, 2026-12-22)

Guitar in the instrument input, headphones on the UX1, alternate setting 2, gain -20 dB.

- **First check, 4+8 ms (15.5 ms in total):** heard in both ears, clean, with "a slight crunch" on hard strums. The input peaked at 0 dBFS, so the likely cause is clipping at the UX1's input and not the monitoring path.
- **Volume:** at -20 dB, slightly quiet with the UX1's volume knob at 1/4, and "very comfortable" at 1/2. The player would not raise the gain.
- **Blind test:** five 30 s trials in a random order, hidden from the user and from the operator until every rating was in. Period 1 ms; only the safety margin changed. No USB frame was missed, late or failed in any trial. The scale ran from 5 (immediate, like an amp) to 1 (cannot play well). Reports: [`5.4-blind-trials.jsonl`](5.4-blind-trials.jsonl).

| Host delay | Total | Trial | Rating |
|---|---|---|---|
| 2 ms | 5.5 ms | B | 5 |
| 6 ms | 9.5 ms | C | 5 |
| 12 ms | 15.5 ms | E | 4 |
| 18 ms | 21.5 ms | D | 4 |
| 24 ms | 27.5 ms | A | 5 |

The ratings do not follow the delay: the longest one also got a 5. It was the first trial, with nothing to compare it to, and each setting was heard only once by one player. So the test shows that every setting up to 27.5 ms was comfortable for this player. It does not show where delay starts to be noticed.

Afterwards the player said that the difference between a 4 and a 5 was not very noticeable, that single notes were needed to judge it, and that no trial was below a 4. They would also have liked to know what each round was measuring. So read the 4s and 5s as the same result. A future test should first play a short and a long delay as references, and say what to listen for.
