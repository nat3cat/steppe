# ADR-0024: The callback shares live work with helpers and never sleeps

## Decision

- **The callback and a few helpers run the live graph together.** They take ready nodes, each exactly once.
  The callback works too, and while it waits for the last node it spins; it never sleeps or yields.
- **A helper has to claim a job before it may read it**, and the callback waits for every claim before it
  goes on. A helper that wakes too late finds the job closed and leaves. No plan is freed while a helper
  can see it.
- **Helpers sleep between callbacks and leave when nothing is left to take**, so the serial end of a graph
  (busses, the master) holds nobody. Automatic sizing follows the measured load over many callbacks, not a
  single spike.
- **While a bridged plug-in keeps the callback waiting, idle helpers sleep** instead of spinning at real-time
  priority: the bridge's thread needs those CPUs.
- **Helpers run at the callback's priority or not at all.** Without real-time permission the graph runs on
  the callback alone.
- **On hybrid CPUs live threads stay on fast cores**, as a set and never one core each, and only when nothing
  else restricts them. Everything rendered ahead stays where the system puts it. It can be switched off.
- **Deadlines are measured**: `engine.status` reports how close callbacks come to their limit, apart from
  the device's own count of dropouts. A block larger than the plan is silence, counted; NaN and infinity
  never reach the device.

## Why

Four demanding live plug-ins fill one core, and live input cannot be rendered ahead. The background pool
sleeps while it waits, which a callback may not do, so this is a pool of its own.

## Alternatives

- **Dropping a late node:** its plug-in has moved on, and live and offline audio would part.
- **Helpers that spin all the time:** burn a core each.
- **Pinning the callback to one fast core:** 752 late cycles in a test where a shared set had none, because
  another audio program used the same core.
- **Keeping background work off the fast cores:** late cycles in every variant tried.
