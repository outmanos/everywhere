---
id: 483
title: Windows: a file whose name ends in a dot is missed when it is made
status: open
area: backend
platform: windows
opened: 2027-01-02
priority: later
---

Made while the program runs it is not found; probably its path is asked for without `\\?\`, where Windows drops the dot. Once it was missing after a rebuild too.

## Done when

Such a file is found at once, and after a rebuild.
