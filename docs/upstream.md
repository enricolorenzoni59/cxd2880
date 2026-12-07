# Upstream status

The driver here is Sony's 1.4.1 code, imported from Linux
[`e5cdd34b5f74`][linux] (2026-02-25). This page tracks what this fork changed,
what was sent to `linux-media`, and what is meant to stay local.

## How we notice an upstream change

`.github/workflows/upstream.yml` runs every Monday and compares every commit
under `drivers/media/dvb-frontends/cxd2880` with the SHAs listed in
`.github/upstream-watch.txt`, which records what this fork has already
inspected. It opens an issue labelled `upstream-watch` when the sets differ and
lists only the new commits. It rebases nothing: it is a reminder, and it stays
quiet while an issue is open.

There is no date window on purpose. Merging into mainline keeps the author and
committer dates of a patch, so a commit that spends more than a few days in a
subsystem tree would fall outside a rolling window and never be noticed. The
path has only a few dozen commits in all of Linux history, so the complete list
is small enough to keep in the repository and the comparison is exact.

The workflow only reads the state; it has no write access to the repository.
The pull request that closes the watch issue regenerates it, after deciding
which commits apply to this tree:

```sh
gh api --paginate \
  "repos/torvalds/linux/commits?path=drivers/media/dvb-frontends/cxd2880&per_page=100" \
  --jq '.[].sha' | sort > .github/upstream-watch.txt
```

The mailing list is the earlier signal — a patch usually shows up on
`linux-media` weeks before it reaches `torvalds/linux` — so
[lore.kernel.org/linux-media/?q=cxd2880][lore] is worth a look when a rebase is
planned.

As of 2026-11-27 the path has not moved since the import: the last upstream
commits are the February 2026 `kmalloc_obj` treewide conversions, which
`e5cdd34b5f74` already contains.

The thread is the source of truth for a submission: where a row says
"submitted", read the link before assuming anything about its state.

## Sent to linux-media

| Change | Patch | Status | Where it lives today |
|---|---|---|---|
| Correct the carrier offset for negative raw values, DVB-T and DVB-T2 | [Carrier offset][patch-offset] | submitted, no decision | `main`, with the cast and a host test |
| Independent frontend state per attached HAT | [Attach state][patch-attach] | submitted, no decision | `main`, in `cxd2880_attach` |
| Keep the TS reader alive through SPI errors and serialise its transfers with frontend I/O | [Thread lifetime][patch-ts] | submitted, no decision | `main`, with the retry loop and the mutex around each SPI command |
| Reduce the routine tuning log messages | [Logging][patch-log] | submitted, no decision | not on `main` |

## Fork-only on purpose

| Change | Why it is not an upstream candidate |
|---|---|
| Debugfs files (`chip_id`, `status`, `status_fast`, `regs`, `lna_thrs`, `iqcap`, `cpucmd`, `ts`, `tsraw`) | The transport-stream and register paths are board diagnostics; `linux-media` does not want a private debug ABI, and some registers are undocumented |
| LNA threshold override | The table is a board-tuning hook with no documented semantics; a debugfs knob is the honest shape for it |
| Source-only DKMS package and the bundled-module conflict handling | Packaging belongs to the distribution, not to the kernel |
| Device-tree overlays for a TV HAT | Raspberry Pi specifics |
| DVBv5 statistics refresh for clients that poll `FE_GET_PROPERTY` | A monitoring policy change; not ported to `main` yet, and upstream has its own view of the caching rules |
| Echo delay, AGC and survey experiments | Measured on one board, semantics not established; kept out of `main` until they are |
| Out-of-tree build, build stamps, vermagic check | Build-system convenience for a DKMS package |

## Policy

- `main` is rebased on the driver import at every kernel release; a local
  change that upstream has merged is dropped, not carried on top.
- A patch sent upstream is re-submitted with the review comments addressed,
  and this page records the new link instead of the old one.
- A change that upstream rejects moves to the "fork-only" section with the
  reason, so the next reader does not try again blind.
- Anything that changes the ABI exposed to user space (debugfs formats) does
  not go upstream: it is documented in [debugfs](debugfs.md) instead.

## Related

- [Features](features.md): what this fork adds to the in-tree driver.
- [Status](status.md): what works, what is experimental and the last hardware
  verification.

[linux]: https://github.com/torvalds/linux/tree/e5cdd34b5f74/drivers/media/dvb-frontends/cxd2880
[patch-offset]: https://lore.kernel.org/linux-media/20261118195135.92439-1-enricolorenzoni59@gmail.com/
[patch-attach]: https://lore.kernel.org/linux-media/20261118220732.29246-2-enricolorenzoni59@gmail.com/
[patch-ts]: https://lkml.iu.edu/hypermail/linux/kernel/2611.2/11078.html
[patch-log]: https://lkml.iu.edu/hypermail/linux/kernel/2611.2/11079.html
[lore]: https://lore.kernel.org/linux-media/?q=cxd2880
