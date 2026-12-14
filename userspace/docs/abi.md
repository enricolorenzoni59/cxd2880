# libcxd2880 ABI policy

This page defines what `libcxd2880` promises to programs that were built
against an older copy of the library, and how a change that breaks that promise
is versioned. It complements the API lifecycle in
[userspace.md](userspace.md) and the packaging layout in
[../packaging/README.md](../packaging/README.md).

## The public surface

The stable ABI consists of:

- the declarations in `include/cxd2880.h` (functions, enums, macros and the
  caller-allocated structs `cxd2880_status`, `cxd2880_stats` and
  `cxd2880_ts_stats`), and
- the exported dynamic symbols of the shared library, with `CXD2880_API_VERSION`
  as the source-level API version.

Nothing in `src/`, `compat/` or `kmod/` is public. `libcxd2880-dvb.so` is an
optional compatibility layer whose `net_*` entry points follow an existing
external interface; it is **not** covered by the stable ABI policy below and may
change between releases. `cxd2880(1)` and `cxd2880-dvb-probe` are tools, not an
ABI.

## Versions and soname

| Thing | Linux | macOS |
|---|---|---|
| Real library file | `libcxd2880.so.<major>` | `libcxd2880.dylib` |
| Linker name (`-lcxd2880`) | `libcxd2880.so` symlink | same file |
| Runtime name (soname / install name) | `libcxd2880.so.<major>` | `@rpath/libcxd2880.dylib` |
| ABI version in the header | `CXD2880_API_VERSION` | `CXD2880_API_VERSION` |
| pkg-config `Version` | same as the API major | same as the API major |

For API v1 the installed Linux files are:

```
/usr/lib/<triplet>/libcxd2880.so.1     real library, SONAME libcxd2880.so.1
/usr/lib/<triplet>/libcxd2880.so       -> libcxd2880.so.1
```

`libcxd2880.so.<major>` is the soname. Programs linked with `-lcxd2880` record
a NEEDED entry of `libcxd2880.so.1`, not the linker symlink, so a rebuilt or
relocated library that keeps the same soname is picked up without relinking.
The symlink exists only for the linker and belongs to the development files.

On macOS the library keeps the unversioned `libcxd2880.dylib` name and carries
`LC_ID_DYLIB` `compatibility_version`/`current_version` `1.0.0`. If a future
major needs a different runtime name, it becomes `libcxd2880.1.dylib` with a
`libcxd2880.dylib` symlink; the compatibility version then follows the major.

The `.deb` package version is independent of the soname: it is derived from the
API major (`1.0.0` for API v1) and can be overridden at build time. Package
version bumps do not imply ABI changes.

### What bumps the major

Bump the ABI major, and therefore the soname, when a change makes a program
built against the previous library misbehave:

- removing or renaming an exported function, or changing its signature;
- changing the value or removing an enumerator;
- changing the layout, field order or type of a caller-allocated struct;
- **adding a field to `cxd2880_status`, `cxd2880_stats` or `cxd2880_ts_stats`**
  (the caller owns the storage, so a new library would write past an old
  caller's struct);
- changing error semantics that callers rely on, for example the sign of a
  return value.

### What does not bump the major

- adding a new function, a new opaque type or a new `cxd2880_*` macro;
- adding a new enumerator with a fresh value, as long as existing values and
  names are unchanged;
- fixing an implementation bug without changing the documented contract;
- adding a new shared library or tool;
- changing packaging paths, the man page or CI.

New data that callers need must arrive through a **new** struct and a **new**
function rather than by growing the existing caller-allocated structs. A
versioned or size-tagged struct is a possible design for the next major, but a
field cannot be appended to `cxd2880_status` or `cxd2880_stats` inside v1.

## Deprecation policy

The header is the source of truth. A public declaration is deprecated, not
removed, in these steps:

1. Mark it in `include/cxd2880.h` with a comment that names the replacement
   and the first release in which it was deprecated. A compiler attribute such
   as `__attribute__((deprecated("use cxd2880_...")))`, guarded for non-GCC
   compilers, is preferred.
2. Keep it working for at least one minor package release (or one release
   cycle), including its tests.
3. Remove it only at the next ABI major, together with the soname bump and a
   note in the release notes.

Deprecation never changes the soname. Removing a deprecated declaration does.
Callers that cannot tolerate warnings can silence the attribute in their build;
the symbol remains exported until the major bump.

## Accepted source-compatibility changes

These are allowed in a minor release without an ABI bump:

- adding a new field to a struct that the library allocates and hands to the
  caller as an opaque pointer (none of the current structs are in this class);
- adding a new function, even if it uses new structs;
- adding a new `CXD2880_*` constant with a value that did not exist before;
- extending documentation and comments.

## How to check a build

```sh
# soname must be libcxd2880.so.1
readelf -d userspace/libcxd2880.so.1 | grep SONAME

# the linker name points at the real file
readlink userspace/libcxd2880.so

# exported symbols and their versions
nm -D --defined-only userspace/libcxd2880.so.1

# pkg-config contract
PKG_CONFIG_PATH=/usr/lib/<triplet>/pkgconfig pkg-config --modversion cxd2880

# a consumer's recorded dependency after linking with -lcxd2880
readelf -d ./consumer | grep NEEDED
```

The userspace CI runs the soname, symlink and pkg-config assertions as part of
its staged-install job; see `.github/workflows/userspace.yml`.

## Compatibility with the kernel driver

The userspace library and the kernel module share source in `kmod/`, but they
do not share a binary interface. The kernel module's ABI is the Linux DVB
frontend ABI and is not affected by this policy. The two can be installed on
the same system; only the SPI device binding decides which one owns a tuner.
