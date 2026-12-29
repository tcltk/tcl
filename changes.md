
The source code for Tcl is managed by fossil.  Tcl developers coordinate all
changes to the Tcl source code at

> [Tcl Source Code](https://core.tcl-lang.org/tcl/timeline)

Release Tcl 9.1.1 arises from the check-in with tag `core-9-1-1`.

Tcl patch releases have the primary purpose of delivering bug fixes
to the userbase.

# Bug fixes
 - All bugfixes released in Tcl 9.0.5
 - [compiled [clock clicks -mi] should give "ambiguous option" error](https://core.tcl-lang.org/tcl/tktview/1ae976)
 - [use an acquire load for the unlocked check and a release store](https://core.tcl-lang.org/tcl/tktview/112af7)
 - [lseq: out of range double count](https://core.tcl-lang.org/tcl/tktview/97dbd7)
 - [Transchan loses input data when written to](https://core.tcl-lang.org/tcl/tktview/6141c1)
 - [execing command that starts with 2 fails](https://core.tcl-lang.org/tcl/tktview/233990)
 - [arguments to TclCreatePipeline cannot start with '|'](https://core.tcl-lang.org/tcl/tktview/186235)
 - [Tcl_GetInterpPath() and Tcl_GetParent() used freed memory](https://core.tcl-lang.org/tcl/tktview/257742)
 - [an error in an execution trace lost the frame of the traced command](https://core.tcl-lang.org/tcl/tktview/afa8c9)
 - ["binary format" with huge counts or offsets](https://core.tcl-lang.org/tcl/tktview/278858)
 - [directory creation temporarily changes the umask](https://core.tcl-lang.org/tcl/tktview/cd6092)
 - [directory creation does not use default acl](https://core.tcl-lang.org/tcl/tktview/623585)
 - [Windows: "file readlink" failed on symbolic links](https://core.tcl-lang.org/tcl/tktview/c8d4f0)
 - [Clock format fails on NetBSD 11.1 on Sparc64](https://core.tcl-lang.org/tcl/tktview/8afd93)
 - [close of a pending socket -async fails and loses the buffered output](https://core.tcl-lang.org/tcl/tktview/251f46)
 - ["gets" > 2 GB panicked](https://core.tcl-lang.org/tcl/tktview/69b4f7)
 - [delete and copy fail in linux when path contains ".."](https://core.tcl-lang.org/tcl/tktview/182700)
 - [regexp engine rejected long patterns as too complex](https://core.tcl-lang.org/tcl/tktview/154e5e)
 - ["string match" reads past the end of a byte array pattern](https://core.tcl-lang.org/tcl/tktview/6170eb)
 - [upvar-11.4 memory leak](https://core.tcl-lang.org/tcl/tktview/4379c3)
 - [after an execution trace callback deletion, commands were no longer compiled inline](https://core.tcl-lang.org/tcl/tktview/21ba1d)
 - [tclZipfs.c picks up the system crypt.h](https://core.tcl-lang.org/tcl/tktview/2f987a)
 - [Wrong macro check for C23 unreachable and fallthrough](https://core.tcl-lang.org/tcl/tktview/318838)
 - [http/pkgIndex.tcl is missing some autoload entries](https://core.tcl-lang.org/tcl/tktview/923bf7)
 - [Why does FileCloseProc preserve standard descriptors during thread exit, but TcpCloseProc does not?](https://core.tcl-lang.org/tcl/tktview/f739b9)

# Updated bundled packages, libraries, standards, data
 - http 2.10.3
 - itcl 4.3.9
 - msgcat 1.7.2
 - sqlite3 3.55.0
 - thread 3.0.8
 - tcltest 2.6.2
 - tcl::idna 1.0.2
 - tzdata 2026f
 - zlib 1.4.0

Release Tcl 9.1.0 arises from the check-in with tag `core-9-1-0`.

Highlighted differences between Tcl 9.1 and Tcl 9.0 are summarized below,
with focus on changes important to programmers using the Tcl library and
writing Tcl scripts.

# Incompatibilities

- [Remove `expr` behavior from `lseq`](https://core.tcl-lang.org/tips/doc/trunk/tip/746.md) *Incompatibility*
- [File paths are now treated as case-insensitive on MacOS](https://core.tcl-lang.org/tcl/tktview/e6ca0b1b) *Incompatibility*
- New command `tcl::registry` as replacement for the `registry` command without needing
the registry package to be loaded. The registry module is now part of the core
Tcl DLL in all build configurations.
- [Custom applications must call Tcl\_FindExecutable or TclZipfs_AppHook to initialize Tcl](https://core.tcl-lang.org/tips/doc/trunk/tip/732.md) *Potential incompatibility*
- [Search path for locating Tcl core script and encodings is changed](https://core.tcl-lang.org/tips/doc/trunk/tip/732.md) *Potential incompatibility*

# New commands and options

- [New options `-backslashes`, `-commands` and `-variables` for `subst` command](https://core.tcl-lang.org/tips/doc/trunk/tip/712.md)
- [New command `unicode` for Unicode normalization](https://core.tcl-lang.org/tips/doc/trunk/tip/726.md)
- [New `timer` command, switch to monotonic clock and microsecond resolution](https://core.tcl-lang.org/tips/doc/trunk/tip/723.md)
- [New `lfilter` command for selecting items from a list](https://core.tcl-lang.org/tips/doc/trunk/tip/735.md)
- [Many new functions from C99](https://core.tcl-lang.org/tips/doc/trunk/tip/745.md), specifically: `acosh()`, `asinh()`, `atanh()`, `cbrt()`, `copysign()`, `dim()`,  `erf()`, `erfc()`, `exp2()`, `expm1()`, `fma()`, `gamma()`, `ldexp()`, `lgamma()`, `log1p()`, `log2()`, `logb()`, `nextafter()`, `remainder()`, `signbit()`, and `trunc()`, and (for functions that return multiple values in their C99 API) the commands: `divmod`, `frexp`, `modf`, and `remquo`. (See [this page](https://en.cppreference.com/w/c/numeric/math.html) for more information about these functions; the Tcl functions are _intentionally_ only thin wrappers around the functions in the C99 standard.)
- [New `switch` option `-integer` to compare values as integers](https://core.tcl-lang.org/tips/doc/trunk/tip/730.md)
- [Reading and writing of child interpreter variables](https://core.tcl-lang.org/tips/doc/trunk/tip/728.md)
- [Updated Tcl Bytecode opcodes](https://core.tcl-lang.org/tips/doc/trunk/tip/720.md)
- [Add support for `\z` in regex as end-of-string anchor](https://core.tcl-lang.org/tcl/info/fbc56b259e)

- New `tcltest::configure` option `-iterations` to control number of iterations of each test.

# New public C API

- [`Tcl_IsEmpty()` &mdash; checks if the string representation of a value would be the empty string](https://core.tcl-lang.org/tips/doc/trunk/tip/711.md)
- [`Tcl_GetEncodingNameForUser()` &mdash; returns name of encoding from user settings](https://core.tcl-lang.org/tips/doc/trunk/tip/716.md)
- [`Tcl_AttemptCreateHashEntry()` &mdash; version of `Tcl_CreateHashEntry()` that returns NULL instead of panic'ing on memory allocation errors](https://core.tcl-lang.org/tips/doc/trunk/tip/717.md)
- [`Tcl_ListObjRange()`, `Tcl_ListObjRepeat()`, `Tcl_ListObjReverse()` &mdash; C API for new list operations](https://core.tcl-lang.org/tips/doc/trunk/tip/649.md)
- [`Tcl_UtfToNormalized()`, `Tcl_UtfToNormalizedDString()` &mdash; C API for Unicode normalization](https://core.tcl-lang.org/tips/doc/trunk/tip/726.md)
- [`Tcl_UtfToExternalEx()` and `Tcl_ExternalToUtfEx()` &mdash; C encoding API supporting output buffers larger than INT_MAX](https://core.tcl-lang.org/tips/doc/trunk/tip/737.md)
- [New API for monotonic clock and microseconds resolution](https://core.tcl-lang.org/tips/doc/trunk/tip/723.md)
- [Windows `auto_execok` enhancements and `exec` search reform](https://core.tcl-lang.org/tips/doc/trunk/tip/753.md)
- [New timer API using long long in stead of Tcl_Time](https://core.tcl-lang.org/tips/doc/trunk/tip/752.md)
- [`Tcl_RegisterPostInitProc` callback for post-initialization of interpreters](https://core.tcl-lang.org/tips/doc/trunk/tip/755.md)

# Performance

- [Memory efficient internal representations](https://core.tcl-lang.org/tcl/wiki?name=New+abstract+list+representations)
for list operations on large lists.
- [Continued 64-bit capacity: Command line arguments larger than 2Gb](https://core.tcl-lang.org/tips/doc/trunk/tip/626.md)
- [Support for long paths on Windows](https://core.tcl-lang.org/tips/doc/trunk/tip/744.md)
- [Faster UTF-8 encoding and I/O](https://core.tcl-lang.org/tcl/wiki?name=Faster+UTF+encoding)
- Faster interpreter creation

# Bug fixes
- [Inconsistent `glob` matching on MacOS](https://core.tcl-lang.org/tcl/tktview/e6ca0b1b)
- [`file normalize` does not uniquely identify a file on MacOS](https://core.tcl-lang.org/tcl/tktview/10890417)
- [Inconsistencies between `cd` and `file normalize` for volume-relative paths on Windows](https://core.tcl-lang.org/tcl/tktview/bca391ab)
- [Tcl cannot run from an arbitrary build directory with --disable-zipfs](https://core.tcl-lang.org/tcl/tktview/006bef5d)
- [Crash on finalization with an active thread running.](https://core.tcl-lang.org/tcl/tktview/e55a589d)
- [Crash on use-after-free in Windows socket thread.](https://core.tcl-lang.org/tcl/tktview/06f19cc4)

# Updated bundled packages, libraries, standards, data
 - Unicode 18.0.0
 - platform 1.2.0: Add support for musl C runtime
