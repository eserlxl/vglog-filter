# Advanced Usage and Customization

## Custom Filtering Rules

See [Filters](USAGE.md#filters) for pattern matching and
[Config File](USAGE.md#config-file) for saving and reloading rules.

A Memcheck suppression can target an error at a particular call site.
For example, save this rule in `memcheck.supp` to suppress a four-byte
invalid read or write in `read_item` called by `parse_file`.

```text
{
   read_item_in_parse_file
   Memcheck:Addr4
   fun:read_item
   fun:parse_file
}
```

```sh
vglog-filter --suppressions memcheck.supp raw.log
```

Use `...` on its own line between the two `fun:` lines to allow intervening
frames. A rule starts at the first frame of the first stack. Library frames
count too, so begin with `...` to skip them. Later stacks are not searched.

Valgrind can write the rules for you. With `--gen-suppressions=all`, the log holds
one below each error that a rule can hide. Copy those that you need into the file,
from `{` to `}`.

The rules are for errors of Memcheck and, with `CoreError:`, for those of
`--track-fds=yes`. They never hide an error of a sanitizer, and rules for other
tools, such as `Helgrind:Race`, are skipped. `Memcheck:Leak` hides leaks of every
kind. A line such as `match-leak-kinds: definite,possible` below it limits the
rule, as in Valgrind.

A faulty rule hides nothing. A warning names its file and line, and the other
rules still count.

In all patterns, `*` stands for any text and `?` for one byte (`é` has two). A
pattern must match the whole name:

- `fun:` takes the function name as the log shows it, with its arguments:
  `fun:parse(int*)` or `fun:parse*`. A mangled name such as `fun:_Z5parsePi`
  also matches the readable name, but only without wildcards.
- `obj:` takes the path that the log shows after `in`, for example
  `obj:/usr/lib/libfoo.so.1` or `obj:*/libfoo.so*`. A frame with a source file
  does not show its object, so only `obj:*` matches it.
- `src:` takes the file name without its directory. A line number can follow.
  It also takes the complete path from the log, but then without wildcards.

For a frame in `/src/main.c:12`:

| Pattern | Matches |
|---|---|
| `src:*.c`, `src:main.c`, `src:main.c:12` | Yes |
| `src:/src/main.c`, `src:/src/main.c:12` | Yes |
| `src:*/main.c`, `src:/src/*.c` | No |

## Debugging and Troubleshooting

Compare the original log with the filtered text. Check
[input trimming](USAGE.md#input-and-output) first, then check the
[error signatures](USAGE.md#error-signatures) if distinct errors appear
to have merged.

### Error Messages and Their Meanings

- `--depth x` gives `Error: --depth: 'x' is not a whole number from 0 to 2147483647`.
- Once the program has read the number, it checks the setting's limits.
  For example, `--depth 1001` gives `Error: depth must be from 0 to 1000`.
  See [Config File](USAGE.md#config-file) for the other limits.
- `--marker: Marker string too long` means a command-line marker exceeds 1024 bytes.

For build flags and debugging symbols, see the [Build Guide](BUILD.md#debug-build).
For other questions, see the [FAQ](FAQ.md).

## Extending vglog-filter

The Developer Guide names the files to change for
[a new parser or report format](DEVELOPER_GUIDE.md#adding-a-parser-or-a-report-format).
See the [Test Suite Guide](TEST_SUITE.md) for testing changes.
