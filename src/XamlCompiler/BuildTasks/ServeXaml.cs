// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License. See LICENSE in the project root for license information.

using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Microsoft.UI.Xaml.Markup.Compiler.MSBuildInterop;

namespace Microsoft.UI.Xaml.Markup.Compiler.Executable
{
    // XamlCompiler.exe --serve <input.json>: keeps the compiler loaded for one project and compiles pages on request.
    // One JSON request per line on stdin, one JSON response per line on stdout (docs\design-notes\xamlcompiler-serve-mode.md).
    internal static class ServeXaml
    {
        private sealed class Request
        {
            public int Id { get; set; }

            // A compile: the pass (1 or 2), the XAML files and, for pass 2, the project's assembly if not the build's.
            public int Pass { get; set; }
            public List<string> Files { get; set; }
            public byte[] LocalAssemblyImage { get; set; }

            // Instead of a compile: the app has (Accept) or doesn't have (Discard) the output of the compiles since the
            // last Accept or Discard.
            public bool Accept { get; set; }
            public bool Discard { get; set; }
        }

        private sealed class Response
        {
            public int Id { get; set; }
            public bool Success { get; set; }
            public double ElapsedMs { get; set; }
            public Dictionary<string, string> Files { get; set; }
            public Dictionary<string, byte[]> Xbf { get; set; }
            public List<MSBuildLogEntry> Diagnostics { get; set; }
        }

        public static int Run(string inputJsonFile)
        {
            var json = new JsonSerializerOptions { Converters = { new JsonStringEnumConverter() } };
            CompilerInputs inputs;
            using (FileStream stream = File.OpenRead(inputJsonFile))
            {
                inputs = JsonSerializer.Deserialize<CompilerInputs>(stream);
            }

            // Each service writes to its own folder, and holds <folder>.lock open while it runs. A folder without a lock
            // file that is held open is left from a service that didn't end normally.
            string root = Path.Combine(Path.GetTempPath(), "XamlCompilerService");
            string outputFolder = Path.Combine(root, Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            using (new FileStream(outputFolder + ".lock", FileMode.CreateNew, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose))
            {
                DeleteFoldersOfEndedServices(root);
                var service = new XamlCompilerService(inputs, outputFolder);
                var stdin = new StreamReader(Console.OpenStandardInput(), new UTF8Encoding(false));
                var stdout = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true };
                // Responses are the only output: anything else the compiler prints goes to stderr.
                Console.SetOut(Console.Error);
                try
                {
                    string line;
                    while ((line = stdin.ReadLine()) != null)
                    {
                        if (string.IsNullOrWhiteSpace(line))
                        {
                            continue;
                        }
                        stdout.WriteLine(JsonSerializer.Serialize(Handle(service, line, json), json));
                    }
                }
                finally
                {
                    DeleteFolder(outputFolder);
                }
            }
            return 0;
        }

        private static Response Handle(XamlCompilerService service, string line, JsonSerializerOptions json)
        {
            int id = 0;
            try
            {
                Request request = JsonSerializer.Deserialize<Request>(line, json);
                id = request.Id;
                if (request.Accept || request.Discard)
                {
                    if (request.Accept)
                    {
                        service.Accept();
                    }
                    else
                    {
                        service.Discard();
                    }
                    return new Response { Id = id, Success = true };
                }
                XamlCompileResult result = service.Compile(request.Pass, request.Files, request.LocalAssemblyImage);
                return new Response
                {
                    Id = id,
                    Success = result.Success,
                    ElapsedMs = result.ElapsedMs,
                    Files = result.Files,
                    Xbf = result.Xbf,
                    Diagnostics = result.Diagnostics,
                };
            }
            catch (Exception e)
            {
                return new Response
                {
                    Id = id,
                    Diagnostics = new List<MSBuildLogEntry> { new MSBuildLogEntry(MSBuildLogEntry.EntryType.Error, null, "WMC9999", null, null, 0, 0, 0, 0, e.ToString()) },
                };
            }
        }

        private static void DeleteFoldersOfEndedServices(string root)
        {
            foreach (string folder in Directory.GetDirectories(root))
            {
                string lockFile = folder + ".lock";
                try
                {
                    // Fails while the service that owns the folder runs.
                    using (new FileStream(lockFile, FileMode.OpenOrCreate, FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose))
                    {
                        DeleteFolder(folder);
                    }
                }
                catch (IOException)
                {
                }
                catch (UnauthorizedAccessException)
                {
                }
            }
        }

        private static void DeleteFolder(string folder)
        {
            try
            {
                Directory.Delete(folder, recursive: true);
            }
            catch (IOException)
            {
            }
            catch (UnauthorizedAccessException)
            {
            }
        }
    }
}
