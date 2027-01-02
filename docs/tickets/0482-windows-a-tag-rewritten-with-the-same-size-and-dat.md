---
id: 482
title: Windows: a tag rewritten with the same size and date keeps its old value
status: open
area: tags
platform: windows
opened: 2027-01-01
priority: medium
---

Tag editors can do that (padding, "keep the date"). The change comes as an event, but the file is not read again. Not looked at on Linux.

## Done when

A test rewrites a tag, puts size and date back, and the new value is found.
