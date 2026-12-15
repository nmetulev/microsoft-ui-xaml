// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License. See LICENSE in the project root for license information.

namespace Microsoft.UI.Xaml.Markup.Compiler.CodeGen
{
    // EnableXamlUpdatableCodegen: the code the C# templates add so that a .NET metadata update (Edit and Continue) can
    // change the app after the compiler service compiles a page again. Each piece is empty without it, so other builds
    // generate the same code as before. CSharpAppPass1 has the pieces for EnableXamlMarkupUpdates.

    internal partial class CSharpAppPass1
    {
        // EnableXamlMarkupUpdates: when the app starts, it tells WinUI that a diagnostics tool can give it new compiled
        // markup (IXamlMarkupUpdateService in XamlOM.WinUI.idl). XamlAllowMarkupUpdates is a flat export of
        // Microsoft.UI.Xaml.dll. App.InitializeComponent runs in every app, also with DISABLE_XAML_GENERATED_MAIN.
        public string MarkupUpdatesImport => !ProjectInfo.AllowMarkupUpdates ? string.Empty :
            "        [global::System.Runtime.InteropServices.DllImport(\"Microsoft.ui.xaml.dll\")]\r\n" +
            "        private static extern void XamlAllowMarkupUpdates();\r\n" +
            "\r\n";

        public string AllowMarkupUpdatesCall => !ProjectInfo.AllowMarkupUpdates ? string.Empty :
            "            // EnableXamlMarkupUpdates: a diagnostics tool can give this app new compiled markup.\r\n" +
            "            XamlAllowMarkupUpdates();\r\n" +
            "\r\n";
    }

    internal partial class CSharpPagePass1
    {
        private bool HasUpdatableBindings => IsUpdatableCodegen && Model.CodeInfo.BindStatus != BindStatus.None;

        // A tool can run InitializeComponent again on a live object (it resets _contentLoaded first). The compiled
        // bindings of the previous run stop, and the new ones start: a live element doesn't raise Loading (a live window,
        // Activated) again.
        public string BeforeLoadComponentForUpdates => !HasUpdatableBindings ? string.Empty :
            "            this.Bindings?.StopTracking();\r\n";

        public string AfterLoadComponentForUpdates => !HasUpdatableBindings ? string.Empty :
            "            if (((object)this as " + Globalize(KnownTypes.FrameworkElement) + ")?.IsLoaded == true ||\r\n" +
            "                (((object)this as " + Globalize(KnownTypes.Window) + ")?.Content as " + Globalize(KnownTypes.FrameworkElement) + ")?.IsLoaded == true)\r\n" +
            "            {\r\n" +
            "                this.Bindings?.Update();\r\n" +
            "            }\r\n";
    }

    internal partial class CSharpPagePass2
    {
        // A static field's " = false" gives the class a static constructor, and Roslyn fails to update the static
        // constructor of a class that an earlier update added (an x:Bind's Bindings class).
        public string StaticFalseInitializer => IsUpdatableCodegen ? string.Empty : " = false";

        // Bindings created before an update that added their tracking have none.
        public string UpdatableNullConditional => IsUpdatableCodegen ? "?" : string.Empty;

        // Bindings that InitializeComponent replaced stay subscribed to Loading (Activated); they don't start again.
        public string ReplacedBindingsGuard => !IsUpdatableCodegen ? string.Empty :
            "                if (!object.ReferenceEquals(this.dataRoot?.Bindings, this))\r\n" +
            "                {\r\n" +
            "                    return;\r\n" +
            "                }\r\n";
    }

    internal partial class CSharpTypeInfoPass2
    {
        private bool HasUpdatableProvider =>
            IsUpdatableCodegen && !Model.IsPass1 && Model.GenerateTypeInfo && !ProjectInfo.EnableTypeInfoReflection;

        // After an update, .NET calls the MetadataUpdateHandler's ClearCache; the provider then forgets what it looked up, so a
        // type or member the update added is found.
        public string MetadataUpdateHandlerAttribute => !HasUpdatableProvider ? string.Empty :
            "[assembly: global::System.Reflection.Metadata.MetadataUpdateHandler(typeof(" +
            Globalize(ProjectInfo.XamlTypeInfoNamespace) + ".XamlTypeInfoProvider))]\r\n";

        public string ResetIfUpdatedCall => !HasUpdatableProvider ? string.Empty :
            "            ResetIfUpdated();\r\n";

        // Locks in GetMemberByLongName's order (members, then types). A lookup made while this thread holds the type lock (one
        // type's creation looking up another) leaves the reset to the next call, which would otherwise take them the other way.
        public string MetadataUpdateMembers => !HasUpdatableProvider ? string.Empty :
            "        private static int s_updateCount;\r\n" +
            "        private int _updateCountSeen;\r\n" +
            "\r\n" +
            "        public static void ClearCache(global::System.Type[] updatedTypes)\r\n" +
            "        {\r\n" +
            "            global::System.Threading.Interlocked.Increment(ref s_updateCount);\r\n" +
            "        }\r\n" +
            "\r\n" +
            "        private void ResetIfUpdated()\r\n" +
            "        {\r\n" +
            "            if (_updateCountSeen != s_updateCount && !global::System.Threading.Monitor.IsEntered(_xamlTypeCacheByType))\r\n" +
            "            {\r\n" +
            "                lock (_xamlMembers)\r\n" +
            "                {\r\n" +
            "                    lock (_xamlTypeCacheByType)\r\n" +
            "                    {\r\n" +
            "                        _updateCountSeen = s_updateCount;\r\n" +
            "                        _xamlTypeCacheByName.Clear();\r\n" +
            "                        _xamlTypeCacheByType.Clear();\r\n" +
            "                        _xamlMembers.Clear();\r\n" +
            "                        _typeNameTable = null;\r\n" +
            "                        _typeTable = null;\r\n" +
            "                    }\r\n" +
            "                }\r\n" +
            "            }\r\n" +
            "        }\r\n" +
            "\r\n";
    }
}
