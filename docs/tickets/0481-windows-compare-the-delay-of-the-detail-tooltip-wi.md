---
id: 481
title: Windows: compare the delay of the detail tooltip with Everything
status: done
area: window
platform: windows
opened: 2027-01-02
closed: 2027-01-02
---

Measured on Windows with Everything 1.5.0.1404a, in milliseconds from the last move of the pointer until the tooltip is there, before the changes of ticket 499:

| | Everything | Everywhere |
|---|---|---|
| The pointer rests on a file in the list | 958 to 987 | 506 to 540 |
| It moves one pixel every 0.1 s | 955 to 973, from its arrival | never |
| On a thumbnail | 387 to 415 | 503 to 537 |
| On a thumbnail, right after scrolling | 490 to 516 | up to 1241 |
| The file changes every 0.2 s | 963 to 990 | 507 to 537, or never |

Since then a move no longer starts the wait again, a change of the list does not end it, and a thumbnail has its tooltip after 400 ms.

## Done

Measured again on Windows: a tooltip comes 485 to 517 ms after the pointer, whether it moves, thumbnails load or the file changes, and 407 to 426 ms on a thumbnail, where Everything takes 490 to 516.
