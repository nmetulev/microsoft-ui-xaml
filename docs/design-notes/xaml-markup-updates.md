# Markup updates: load new compiled markup into a running app

This note describes `IXamlMarkupUpdateService` (`XamlOM.WinUI.idl`). With this optional interface, a diagnostics tool
can give a running app new compiled markup (`.xbf`) for the app's own components.

## What a tool can do

A tool gets the interface with `QueryInterface` on the XamlDiagnostics instance that it is sited on. The interface has
these methods:

| Method | What the runtime does |
|---|---|
| `SetComponentXbf(uri, size, xbf)` | Copies `xbf`. Later loads of the component at `uri` read these bytes instead of the `.xbf` in the app. |
| `AdviseComponentLoaded(callback, &cookie)` | Calls `callback->OnComponentLoaded(component, uri)` after each successful `Application.LoadComponent`. |
| `UnadviseComponentLoaded(cookie)` | Stops the calls for `cookie`. |
| `InvalidateTypeCaches()` | Forgets the type names and the members that it did not find before. Use it after the app's types change. |

Example: a developer changes the text of a button in `MainPage.xaml` from "Save" to "Send".

1. The tool compiles `MainPage.xaml` with the XAML compiler and gets `MainPage.xbf`.
2. The tool calls `SetComponentXbf(L"ms-appx:///MainPage.xaml", size, bytes)`.
3. The tool creates the page again, for example with `Frame.Navigate`.
4. The new page reads the new markup. The button shows "Send".

The runtime does not change objects that already exist. The tool decides what to create again.

## Permission

The runtime accepts the calls only when both of these conditions are true:

- A diagnostics tool is attached (the XamlDiagnostics runtime feature is on).
- The app allowed markup updates when it started: it called `XamlAllowMarkupUpdates`, a flat export of
  `Microsoft.UI.Xaml.dll`.

The app declares this in its own code. When a C# project sets `EnableXamlMarkupUpdates=true`, the XAML compiler adds the
call to the generated `App.InitializeComponent`. The default is `false`, and then the generated code has no call. An app
without a generated `App` class (for example, an app with XAML islands) can call the export from its own startup code.

The runtime records the call in one process-wide flag. The flag stays on until the process ends. Each method checks
both conditions when it is called. If either is false, the method returns `E_XAMLMARKUPUPDATE_NOTENABLED` and the
runtime does not change its behavior.

The flag records the developer's intent. It is not a boundary against code that already runs in the app process. Such
code can call the export, as it can change the app in other ways. A diagnostics tool must already be able to load a dll
into the app to attach.

## How it works

- **Markup.** `ResourceManager::TryGetLocalResource` asks the table of new markup first. The table accepts only
  `ms-appx:///` and `ms-resource:///Files/` URIs of the app's own `.xaml` and `.xbf` files. It refuses WinUI's own markup.
- **Caches.** The node stream cache, the default style cache and the parser's type and property caches keep data from
  earlier loads. Each cache stores the value of a generation counter. When the counter changes, the cache drops only
  the entries that the update can change. Each UI thread refreshes its own caches the next time that it uses them. No
  thread changes the caches of another thread.
- **Resources.** When markup loads again onto a component that exists (for example, `InitializeComponent` runs again),
  the component gets a new, empty `Resources` dictionary first, as a new instance has. If the load fails, the component
  gets its old dictionary back. The runtime does not empty a component that is itself a `ResourceDictionary`. For those
  components, the tool creates a new instance.
- **Implicit styles.** When a tool replaces a dictionary, `InvalidateImplicitStyles` looks up all implicit styles again.
  XamlDiagnostics uses the same call to remove implicit styles. After a markup update, a flag tells the two cases apart.
- **Types.** After `InvalidateTypeCaches`, names that were not found are looked up again. A custom type that the app
  already uses keeps its index and its properties. The next member lookup on it that finds nothing asks the metadata
  provider for the type again.

## Threads and lifetime

- All methods can be called from any thread. The load callback runs on the thread that loads the component.
- The list of callbacks and its "has callbacks" flag change together under one lock. The runtime calls the callbacks
  outside the lock, so a callback can unadvise itself. A call that started before `UnadviseComponentLoaded` returned
  can still finish on another thread.
- The table of new markup and the list of callbacks are process-wide and are never freed. Code that runs during process
  shutdown can still read them, and the runtime does not release a tool's callback after the tool's dll unloads.
- The runtime keeps each new `.xbf` until the core shuts down. The parser cache uses the address of the buffer as a key.
  Each update uses memory about the size of one compiled page.

## Not in this change

- A way to validate an `.xbf` before the runtime uses it. A tool finds a bad `.xbf` when the next load fails.
- Updates to objects that already exist. The tool creates them again.
- Text XAML (`XamlReader.Load`) and WinUI's own markup.
