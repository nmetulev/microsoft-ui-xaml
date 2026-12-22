# Markup changes in a running app

This note describes the runtime support for a tool that shows a XAML change in a running app without a restart. The
runtime part is small. The tool and the XAML compiler do most of the work.

## The design in one example

A developer changes the text of a button in `MainPage.xaml` from "Save" to "Send" while the app runs. The app was
built with the XAML compiler's opt-in code generation for this scenario (a separate compiler change, off by default).

1. The tool compiles `MainPage.xaml` and writes the new `.xbf` next to the original, with a new name:
   `<app folder>\Views\MainPage.u1.xbf`.
2. The tool sets AppContext data in the app:
   `Microsoft.UI.Xaml.Markup.ComponentUri:ms-appx:///Views/MainPage.xaml` = `ms-appx:///Views/MainPage.u1.xaml`.
3. The tool creates the page again. The generated `InitializeComponent` reads the data and calls
   `Application.LoadComponent` with the new URI.
4. WinUI looks for `MainPage.u1.xbf` (it replaces the `.xaml` extension), does not find it in the `.pri` file, and
   reads it from the app folder. The button shows "Send".

WinUI already does steps 3 and 4. The file is a real `.xbf`, so `x:Name` fields, event handlers and `x:Bind` connect
as they do after a build. Each change needs a new URI, because WinUI caches parsed markup by URI for the life of the
process.

## What the runtime adds

| Change | Why the design needs it |
|---|---|
| Export `XamlNotifyTypesChanged` | A .NET code update can add a type or a member that new markup uses. WinUI caches "not found" for the life of the process. The export makes WinUI ask the metadata provider again. |
| `Application.LoadComponent` clears the error service first | Without it, after one load fails, the next failed load reports the earlier error. |
| A new template can take an element that an old part holds | Loading `App.xaml` again gives each live control a new style. On WinUI Gallery, an old template part stayed alive and kept a `UIElement`, so layout failed with `E_INVALIDARG` and the app ended. |
| Implicit styles stay when a dictionary is replaced while XamlDiagnostics is attached | Loading `App.xaml` or a dictionary again replaces `Resources`. With a diagnostics tool attached, this removed the implicit styles of the subtree. |

The last three are also problems in WinUI without any tool. Each has its own commit and test.

## XamlNotifyTypesChanged

```cpp
extern "C" HRESULT WINAPI XamlNotifyTypesChanged();   // Microsoft.UI.Xaml.dll, PRIVATE
```

The call:

- removes the custom type names that no metadata provider knew (`MetadataAPI::InvalidateCustomTypeCaches`). These
  entries stay in the type list, because `KnownTypeIndex` values are indices into it;
- marks each resolved custom type. The next member lookup on the type that finds nothing asks the provider for the
  type again (`MetadataAPI::RefreshChangedCustomType`). The type keeps its index and its properties, so live objects,
  styles and bindings keep working. The earlier `IXamlType` stays alive until the metadata is reset, because callers
  of `GetXamlTypeNoRef` hold no reference;
- increments `XamlMarkupUpdate::g_typeCacheGeneration`. The parser caches (`XamlSchemaContext`, `XamlNamespace`,
  `XamlType`) remember the value that they were filled under. On their next lookup, they forget their misses. Each
  UI thread refreshes its own caches, so no thread touches another thread's caches. The counter is inline in a header,
  because the parser also ships in binaries without the rest (GenXbf).

Until an app calls the export, nothing changes.

## Limits

- `Themes/Generic.xaml` loads from a fixed URI and is cached, so a change needs a restart.
- An app installed from an `.msix` has a read-only folder, so a change needs a restart.
- Text `.xaml` at the new URI loads, but `x:Bind` does not connect. The tool must deliver `.xbf`.
- `ms-appdata:` and `file:` URIs do not work: WinUI looks for an `.xbf` only for `ms-appx` and `ms-resource`.

## Tests

| Change | Test |
|---|---|
| Type cache refresh | `MetadataUnitTests` (`Microsoft.UI.Xaml.Tests.Isolated.Framework.Metadata.dll`): a new type name, and a new member on a type that is already used. |
| Error service | `ParserIntegrationTests::LoadComponentReportsItsOwnErrorAfterAnEarlierFailure` |
| Re-template | `ControlTemplateIntegrationTests::NewTemplateTakesElementFromOldPartThatIsStillAlive` |
| Implicit styles | `StyleTests::ReplacedResourcesKeepImplicitStyles` (XamlDiagnostics) |
