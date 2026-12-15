# XAML compiler: serve mode

A tool that updates a running app after its markup changes can run the real XAML compiler on every change, so the app
gets exactly what a build would produce. `XamlCompiler.exe --serve` makes that practical: it keeps the compiler loaded
and compiles only the pages that changed.

Builds don't change.

## Serve mode

```
XamlCompiler.exe --serve <input.json>
```

`input.json` is the pass 2 input that a build already writes next to the generated files (`obj\...\input.json`, written
when the build uses the XAML compiler executable). The service reads one JSON request per line on stdin and writes one
JSON response per line on stdout.

### Compile

```json
{"Id":1,"Pass":2,"Files":["Views\\MainPage.xaml"],"LocalAssemblyImage":null}
```

| Field | Meaning |
|---|---|
| `Pass` | 1 or 2, as in a build. Pass 1 generates the code that the project's C# compiles against. Pass 2 generates the rest (`.g.cs`, the edited `.xaml` and `.xbf`). |
| `Files` | The XAML files to compile, relative to the project or full paths. A file that the project doesn't list yet is compiled as a new page. |
| `LocalAssemblyImage` | Pass 2, optional: the project's assembly as base64, for example a metadata-only emit of C# that the build hasn't compiled yet. Without it, the service reads the build's assembly. |

```json
{"Id":1,"Success":true,"ElapsedMs":92.4,"Files":{"C:\\app\\obj\\...\\MainPage.g.cs":"..."},"Xbf":{"C:\\app\\obj\\...\\MainPage.xbf":"<base64>"},"Diagnostics":[]}
```

- `Files` and `Xbf` hold the generated files of the requested pages, keyed by where the build puts them. The service
  writes them to a folder of its own and never to the build's folders.
- `Diagnostics` are the errors and warnings that a build would report (`Type`, `ErrorCode`, `File`, `LineNumber`,
  `ColumnNumber`, `Message`).
- A pass 2 also returns `XamlTypeInfo.g.cs` when it has to generate it: on the first pass 2, and on any compile whose
  pages use a type or member that the app's `XamlTypeInfo` doesn't have. To generate it, the service compiles every
  page, as a build does (about 2 s warm on WinUI Gallery). Other compiles take about 0.1 s per pass.

### Accept and discard

```json
{"Id":2,"Accept":true}
{"Id":3,"Discard":true}
```

What a compile learns (the pages it added, what the app's `XamlTypeInfo` contains) is pending until the host accepts or
discards it. The host sends `Accept` when the running app has the output of the compiles since the last `Accept` or
`Discard`, and `Discard` when the app didn't take it (for example, the C# update failed). After `Discard`, the next
compile works from what was last accepted, so it returns `XamlTypeInfo.g.cs` again if the app doesn't have it. The
response has only `Id` and `Success`.

A host that never sends either still gets correct compiles, as long as the app takes every compile's output.

### Running next to a build

The service never writes the build's files. It reads assemblies into memory instead of keeping them open, and it writes
its output to a new folder under `%TEMP%\XamlCompilerService`, which it deletes when it exits. A service that was
killed leaves its folder behind; the next service deletes it. So a build can run while the service is running.
