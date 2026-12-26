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
frames. A rule can also match an object with `obj:` or a source file with
`src:`.

## Debugging and Troubleshooting

Compare the original log with the filtered text. Check
[input trimming](USAGE.md#input-and-output) first, then check the
[error signatures](USAGE.md#error-signatures) if distinct errors appear
to have merged.

### Error Messages and Their Meanings

- `Invalid integer` means the argument could not be read as a non-negative integer.
- `depth must be from 0 to 1000` names the setting and its limits.
  See [Config File](USAGE.md#config-file) for the other limits.
- `Marker string too long` means a command-line marker exceeds 1024 bytes.

For build flags and debugging symbols, see the [Build Guide](BUILD.md#debug-build).
For other questions, see the [FAQ](FAQ.md).

## Extending vglog-filter

See the [Developer Guide](DEVELOPER_GUIDE.md) for contribution guidelines
and the [Test Suite Guide](TEST_SUITE.md) for testing changes.
