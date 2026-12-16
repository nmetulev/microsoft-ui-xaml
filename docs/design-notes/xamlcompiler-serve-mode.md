# XAML compiler: serve mode and updatable code generation

A tool that updates a running app after its markup changes can run the real XAML compiler on every change, so the app
gets exactly what a build would produce. Two pieces make that practical:

1. **Serve mode**: `XamlCompiler.exe --serve` keeps the compiler loaded and compiles only the pages that changed.
2. **Updatable code generation** (opt-in, C#): the generated code is shaped so that a .NET metadata update (Edit and
   Continue) can apply each new compile to the running app.

Builds that don't ask for either are unchanged.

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
- A pass 2 also returns `XamlTypeInfo.g.cs` when it has to generate it: on the first pass 2 (with updatable code
  generation, the build records what `XamlTypeInfo` has instead, see below), and on any compile whose pages use a type
  or member that the app's `XamlTypeInfo` doesn't have. To generate it, the service compiles every page, as a build
  does (about 2 s warm on WinUI Gallery). Other compiles take about 0.1 s per pass.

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

## Updatable code generation

`EnableXamlUpdatableCodegen=true` (an MSBuild property, off by default and not tied to a configuration) turns it on for
C# projects. A tool that uses serve mode sets it on its own builds. The service uses whatever the build's `input.json`
says. When the property is off, the generated code is byte-identical to the code generated without this feature
(`UpdatableCodegen_OffMatchesMasters` checks this against masters from the compiler before the change).

| Change | Why |
|---|---|
| The pass 1 file is `<Page>.i.g.cs` instead of `<Page>.g.i.cs`. | .NET metadata updates ignore files named `*.g.i.cs` (they are treated as WPF design-time files), and `x:Name` fields are declared there. |
| Connection IDs stay with their elements. | Generated fields and Bindings classes are named after connection IDs, and a metadata update can't change the type of a field. A build numbers elements in document order as before, and records a key for each element. The service gives a known element its recorded ID, and a new element the next unused ID. The key is the element's type, its `x:Name` and other `x:` directives, the names of its members that have an event or an `x:Bind` (not the handler or the binding), the template it is in, and its position among siblings with the same key. Each recorded ID also has a hash of the element's markup: of the siblings with the same key, each first gets the ID whose markup it still has, so adding a sibling (a second `DataTemplate` with the same `x:DataType`, for example) doesn't move the others. So an edit of a binding or a handler keeps the ID, and so does inserting an element. A `DataTemplate`'s Bindings class is named after the template, not after its first element, so wrapping or replacing that element doesn't rename the class. |
| Static fields have no `= false` initializers. | A static initializer adds a static constructor, and Roslyn fails to update the static constructor of a class that an earlier update added. |
| `InitializeComponent` can run again. | A tool can reset `_contentLoaded` and call it again on a live object. The previous compiled bindings stop (`StopTracking`) and the new ones start (`Update`), because a loaded element doesn't raise `Loading` again. Replaced Bindings objects ignore later `Loading` and `Activated` events. |
| `InitializeComponent` can load markup from another URI. | Before `LoadComponent`, it reads the AppContext data `Microsoft.UI.Xaml.Markup.ComponentUri:<URI>`, where `<URI>` is the component's own URI (for example `ms-appx:///MainPage.xaml`). If a tool set it to a string, the component loads that URI instead. A tool writes a new `.xbf` to the app folder under a new name, sets the data, and creates the component again. No C# update is needed to change the URI. |
| `InitializeComponent` reports each load. | After `LoadComponent`, it calls the `Action<object>` in the AppContext data `Microsoft.UI.Xaml.Markup.ComponentLoaded`, if a tool set one, with the component. So a tool knows which live objects loaded which markup. |
| `XamlTypeInfo` has a `MetadataUpdateHandler`. | After an update, .NET calls `XamlTypeInfoProvider.ClearCache`. The provider then forgets what it looked up, so it finds the types and members that an update added. |
| The service keeps the `XamlTypeInfo` order. | New types and members go at the end, so adding one doesn't renumber the others. Types and members that the app has but the pages no longer use are kept, so the accessors that WinUI already looked up keep their numbers. The order depends on which pages a build regenerated, so it can't be computed again by compiling every page. |

### The compile history

A build with the property writes `obj\...\XamlCompileHistory\`:

- `build.txt`: a new ID for every build.
- `<hash>.ids`: one file per page, with the connection ID keys.
- `typeinfo.txt` and `members.txt`: the type and member order of `XamlTypeInfo`.
- `known.txt`: the types and members in `XamlTypeInfo`. The service starts from it, so a compile whose output the app
  never gets (a host's warm-up, for example) can't make it think the app has a type that it doesn't.

These are lists of names and numbers; the history has no copies of generated code. A build only writes these files and
never reads them, so its output doesn't depend on earlier builds. Turning the property on or off regenerates every page.
The build notes which kind of code is in `obj` in `XamlUpdatableCodegen.txt`, next to the folder. A build without the
property leaves `XamlCompileHistory\` alone, because an app started from an earlier build may still be running.

The service changes these values in memory. On `Accept`, it writes what changed to `XamlCompileHistory\session\`, tagged
with the `build.txt` that it continues, with the contents of the app's `XamlTypeInfo` and the pages it added. On
`Discard`, it goes back to the accepted values. A service started again on the same build (after a crash or a restart)
carries on from what was accepted. After a new build, the session files are ignored and deleted.

### What a host does

- Start the service after a build of the project with the property, from that build's `input.json`. An editor's
  design-time build rewrites `input.json` with its own pass 1 inputs, so take a copy when the build finishes. If the
  service was started from inputs that aren't a build's pass 2, it answers every compile with an error.
- On a change: pass 1 for the changed pages, compile the C#, pass 2 with the new assembly image, apply the C# update,
  and write the `.xbf` to the app folder under a new name. Set `Microsoft.UI.Xaml.Markup.ComponentUri:<URI>` to the new
  URI, and create the component again. Then send `Accept`, or `Discard` if the app didn't take the change.
- After applying an update, call the app's `MetadataUpdateHandler`s (`ClearCache`).
- Error `WMC1015` means that the change needs the app to restart: the app's `XamlTypeInfo` has a type or member that the
  change renamed or removed. Nothing is wrong with the service. Keep it running, and restart the app from a new build.
- After restarting the app from a new build, do nothing: the service notices the build's new `build.txt`.

### Limits

- `XamlTypeInfo` changes need a compile of every page.
- An element inserted before siblings with the same key (same type, same directives, same bound and event members) moves
  their IDs along by one among them. The fields keep their types, so a metadata update can still apply the change.
- A metadata update can't remove a field, a type or a method that an earlier update added. When the markup no longer
  generates such a member, the tool has to keep it in the C# it compiles.
- `ApiInformation` flags for conditional XAML namespaces still have static initializers.
- C++/WinRT and VB get none of the code generation changes.
