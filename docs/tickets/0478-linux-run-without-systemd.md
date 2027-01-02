---
id: 478
title: Linux: run without systemd
status: open
area: packaging
platform: linux
opened: 2027-01-01
priority: later
---

For Artix and others. There is only a systemd unit, the package depends on `systemd`, and `es -restart-service` and the window call `systemctl`.

- Service files for OpenRC, runit, dinit and s6, with what the unit's limits did where they can do it.
- `systemd` is no longer a hard dependency.
- The README and the wiki say how.

Planned for the version after 1.0.1.

## Done when

Everywhere installs, starts and restarts on a system without systemd, tried on Artix.
