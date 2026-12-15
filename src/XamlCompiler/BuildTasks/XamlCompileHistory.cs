// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License. See LICENSE in the project root for license information.

namespace Microsoft.UI.Xaml.Markup.Compiler
{
    using System;
    using System.Collections.Generic;
    using System.IO;
    using System.Linq;
    using System.Security.Cryptography;
    using System.Text;

    // EnableXamlUpdatableCodegen: what a build records for the compiler service (XamlCompilerService) in
    // <generated files folder>\XamlCompileHistory, and what the compiles the service's host accepted changed since then.
    // The service needs it to generate code that the app built by that build can take as a .NET metadata update.
    //
    // The build writes:
    //   build.txt                      a new ID for every build: the app runs the code of one build, so the service
    //                                  starts again from the build's state when it changes
    //   <hash of the class name>.ids   each page's connection ID keys (see ConnectionIdKeys)
    //   typeinfo.txt                   the order of the types in XamlTypeInfo
    //   members.txt                    the order of the members in XamlTypeInfo (their accessors are numbered by it)
    //   known.txt                      the types and members in XamlTypeInfo: what the app has, before any compile of the
    //                                  service (whose output the app may never get)
    //
    // The service changes these values in memory as it compiles. When its host accepts the compiles (the app took their
    // code), it writes the changed values to session\, with pages.txt (the pages the service added). When the host
    // discards them, the values go back to the accepted
    // ones. session\build.txt and the first line of each file name the build; a session of another build is deleted. A
    // service started again on the same build carries on from what was accepted.
    //
    // A build without EnableXamlUpdatableCodegen leaves XamlCompileHistory\ alone: an app started from an earlier build
    // with it may still be running. It deletes XamlUpdatableCodegen.txt (next to the folder), which says the generated code
    // is updatable codegen, so the next build with the property generates every page again.
    //
    // A build only writes its files and never reads them or session\, so its output doesn't depend on an earlier build or
    // on the service. The service never writes the build's files. Every file is replaced in one step, and read with sharing
    // that allows that, so a build can run while the service is running.
    internal sealed class XamlCompileHistory
    {
        public const string FolderName = "XamlCompileHistory";

        private readonly string _folder;
        private readonly string _sessionFolder;
        private string _baseline;
        private readonly Dictionary<string, object> _values = new Dictionary<string, object>(StringComparer.OrdinalIgnoreCase);
        private readonly Dictionary<string, Func<string>> _changed = new Dictionary<string, Func<string>>(StringComparer.OrdinalIgnoreCase);

        public XamlCompileHistory(string buildOutputFolder)
        {
            _folder = FolderOf(buildOutputFolder);
            _sessionFolder = Path.Combine(_folder, "session");
        }

        public static string FolderOf(string outputFolder) => Path.Combine(outputFolder, FolderName);

        // Before a compile: if a build has run since the last one, the service starts again from that build.
        public void Refresh()
        {
            string baseline = ReadIfExists(Path.Combine(_folder, BaselineName)) ?? string.Empty;
            if (baseline == _baseline)
            {
                return;
            }
            _baseline = baseline;
            _values.Clear();
            _changed.Clear();
            // A session of an earlier build is over.
            if (Directory.Exists(_sessionFolder) && ReadIfExists(Path.Combine(_sessionFolder, BaselineName)) != baseline)
            {
                try
                {
                    Directory.Delete(_sessionFolder, recursive: true);
                }
                catch (IOException)
                {
                    // Files of an earlier build are ignored anyway.
                }
                catch (UnauthorizedAccessException)
                {
                }
            }
        }

        // The host accepted the compiles since the last Accept or Discard: write what they changed. A value that is still
        // the build's needs no session file.
        public void Accept()
        {
            foreach (KeyValuePair<string, Func<string>> change in _changed)
            {
                string path = Path.Combine(_sessionFolder, change.Key);
                string text = change.Value();
                if (!File.Exists(path) && text == ReadIfExists(Path.Combine(_folder, change.Key)))
                {
                    continue;
                }
                WriteIfChanged(Path.Combine(_sessionFolder, BaselineName), _baseline);
                WriteIfChanged(path, _baseline + "\n" + text);
            }
            _changed.Clear();
        }

        // The host discarded the compiles since the last Accept or Discard: the values are read again from the files.
        public void Discard()
        {
            _values.Clear();
            _changed.Clear();
        }

        // The connection IDs given out for a class so far. A compile adds its new elements to the same dictionary.
        public Dictionary<string, int> ConnectionIds(string className)
        {
            string name = Hash(className) + ".ids";
            Dictionary<string, int> ids = Get(name, ParseConnectionIds);
            _changed[name] = () => FormatConnectionIds(className, ids);
            return ids;
        }

        // The type order of the XamlTypeInfo the app has.
        public IList<string> TypeOrder
        {
            get { return Get(TypeOrderName, text => ParseLines(text).ToList()); }
            set { Set(TypeOrderName, value, () => FormatLines(value)); }
        }

        // The member order of the XamlTypeInfo the app has.
        public IList<string> MemberOrder
        {
            get { return Get(MemberOrderName, text => ParseLines(text).ToList()); }
            set { Set(MemberOrderName, value, () => FormatLines(value)); }
        }

        // The types and members the XamlTypeInfo the app has contains (see XamlCompilerService): the build's, or what the
        // accepted compiles generated. Null for a build from before the build wrote it.
        public HashSet<string> KnownTypeInfo
        {
            get { return Get(KnownTypeInfoName, text => text == null ? null : new HashSet<string>(ParseLines(text), StringComparer.Ordinal)); }
            set { Set(KnownTypeInfoName, value, () => FormatLines(value.OrderBy(k => k, StringComparer.Ordinal))); }
        }

        // The pages the service added (paths relative to the project).
        public IList<string> AddedPages
        {
            get { return Get("pages.txt", text => ParseLines(text).ToList()); }
            set { Set("pages.txt", value, () => FormatLines(value)); }
        }

        public static void WriteConnectionIds(string folder, string className, IDictionary<string, int> ids)
        {
            WriteIfChanged(Path.Combine(folder, Hash(className) + ".ids"), FormatConnectionIds(className, ids));
        }

        public static void WriteTypeOrder(string folder, IEnumerable<string> typeNames)
        {
            WriteIfChanged(Path.Combine(folder, TypeOrderName), FormatLines(typeNames));
        }

        public static void WriteMemberOrder(string folder, IEnumerable<string> memberKeys)
        {
            WriteIfChanged(Path.Combine(folder, MemberOrderName), FormatLines(memberKeys));
        }

        public static void WriteKnownTypeInfo(string folder, IEnumerable<string> keys)
        {
            WriteIfChanged(Path.Combine(folder, KnownTypeInfoName), FormatLines(keys.OrderBy(k => k, StringComparer.Ordinal)));
        }

        // Last, once the build's other files are written.
        public static void WriteBaseline(string folder)
        {
            WriteIfChanged(Path.Combine(folder, BaselineName), Guid.NewGuid().ToString("N"));
        }

        // Whether the generated code in outputFolder (from the last build) is of the other kind than this build makes, so
        // every page is generated again.
        public static bool DoesCodegenDiffer(string outputFolder, bool updatableCodegen)
        {
            bool marker = File.Exists(CodegenMarkerOf(outputFolder));
            return updatableCodegen ? !marker || !File.Exists(Path.Combine(FolderOf(outputFolder), BaselineName)) : marker;
        }

        // At the end of a build. The marker sits next to XamlCompileHistory\, not in it: a build without the property never
        // touches that folder.
        public static void SetCodegen(string outputFolder, bool updatableCodegen)
        {
            string marker = CodegenMarkerOf(outputFolder);
            if (updatableCodegen)
            {
                WriteIfChanged(marker, "This folder's generated XAML code is updatable codegen (EnableXamlUpdatableCodegen).\n");
            }
            else if (File.Exists(marker))
            {
                File.Delete(marker);
            }
        }

        private static string CodegenMarkerOf(string outputFolder) => Path.Combine(outputFolder, "XamlUpdatableCodegen.txt");

        private const string BaselineName = "build.txt";
        private const string TypeOrderName = "typeinfo.txt";
        private const string MemberOrderName = "members.txt";
        private const string KnownTypeInfoName = "known.txt";

        // File names are hashed: class names can be long, and the compiler runs where paths are limited to 260 characters.
        internal static string Hash(string text)
        {
            using (var sha = SHA256.Create())
            {
                byte[] hash = sha.ComputeHash(Encoding.UTF8.GetBytes(text));
                return BitConverter.ToString(hash, 0, 8).Replace("-", string.Empty);
            }
        }

        // The current value: a compile's, what was accepted for this build, or else the build's file.
        private T Get<T>(string name, Func<string, T> parse)
        {
            if (_baseline == null)
            {
                Refresh();
            }
            if (!_values.TryGetValue(name, out object value))
            {
                string session = ReadIfExists(Path.Combine(_sessionFolder, name));
                string prefix = _baseline + "\n";
                value = parse(session != null && session.StartsWith(prefix, StringComparison.Ordinal)
                    ? session.Substring(prefix.Length)
                    : ReadIfExists(Path.Combine(_folder, name)));
                _values[name] = value;
            }
            return (T)value;
        }

        private void Set(string name, object value, Func<string> format)
        {
            if (_baseline == null)
            {
                Refresh();
            }
            _values[name] = value;
            _changed[name] = format;
        }

        private static Dictionary<string, int> ParseConnectionIds(string text)
        {
            var ids = new Dictionary<string, int>(StringComparer.Ordinal);
            foreach (string line in ParseLines(text).Skip(1))
            {
                int tab = line.IndexOf('\t');
                ids[line.Substring(tab + 1)] = int.Parse(line.Substring(0, tab), System.Globalization.CultureInfo.InvariantCulture);
            }
            return ids;
        }

        private static string FormatConnectionIds(string className, IDictionary<string, int> ids)
        {
            return FormatLines(new[] { className }.Concat(ids.OrderBy(p => p.Value).Select(p => p.Value + "\t" + p.Key)));
        }

        private static IEnumerable<string> ParseLines(string text)
        {
            return text?.Split(new[] { '\n' }, StringSplitOptions.RemoveEmptyEntries) ?? Enumerable.Empty<string>();
        }

        private static string FormatLines(IEnumerable<string> lines)
        {
            return string.Concat(lines.Select(l => l + "\n"));
        }

        private static string ReadIfExists(string path)
        {
            try
            {
                using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var reader = new StreamReader(stream))
                {
                    return reader.ReadToEnd();
                }
            }
            catch (FileNotFoundException)
            {
                return null;
            }
            catch (DirectoryNotFoundException)
            {
                return null;
            }
        }

        private static void WriteIfChanged(string path, string text)
        {
            if (ReadIfExists(path) == text)
            {
                return;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            File.WriteAllText(temp, text);
            if (File.Exists(path))
            {
                File.Replace(temp, path, null);
            }
            else
            {
                File.Move(temp, path);
            }
        }
    }
}
