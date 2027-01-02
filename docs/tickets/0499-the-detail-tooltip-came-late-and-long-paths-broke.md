---
id: 499
title: The detail tooltip came late, and long paths broke after the drive
status: done
area: window
platform: all
opened: 2027-01-02
unconfirmed:
  - windows: the two faults of the opening animation no longer happen
closed: 2027-01-02
---

Every refresh of the list stopped a tooltip that was waited for, and each small movement of the mouse started the wait again. A long path had "E:" alone in the first line.

## Done

Neither holds it back now, and a path goes on in the next line only after a separator. A text that fits on the screen has each line whole; the last one was cut off.

A tooltip left while it appeared stayed on the screen, and a window closed then left the program running: Qt's opening animation is off.
