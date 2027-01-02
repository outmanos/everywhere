---
id: 497
title: Linux: files put on a stick after it was mounted
status: done
area: service
platform: linux
opened: 2027-01-02
closed: 2027-01-02
---

A drive that is mounted later cannot be followed live without more rights. It was read at once and then every 5 minutes, so files put on an empty stick were missing until then.

## Done

The service looks every 3 seconds at how much was written to such a drive and at the room left on it, without reading it, and reads it again when that changed. A test of the rule, and one in a virtual machine: a file put on a FAT stick is found within 12 seconds, a renamed one within 45.
