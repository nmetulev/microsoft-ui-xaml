// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License. See LICENSE in the project root for license information.

namespace Microsoft.UI.Xaml.Markup.Compiler
{
    using System;
    using System.Collections.Generic;
    using System.Linq;
    using System.Xaml;
    using XamlDom;

    // EnableXamlUpdatableCodegen: connection IDs that don't change when other markup in the page changes.
    //
    // Generated fields and Bindings classes are named after connection IDs, and a .NET metadata update can't change the
    // type of a field. A build numbers elements in document order, as it always has, and records a key for each one. The
    // compiler service then gives an element whose key it has seen the same ID, and a new element the next unused ID, so
    // inserting an element doesn't renumber the others, and an ID is never given to a different element.
    //
    // An element's key: the key of the template it is in, its type, the markup that shapes its generated code (x:Name and
    // other x: directives, with their values; the members that have an event or an x:Bind, without the handler or the
    // binding), and, if elements before it in the same template have all of that too, how many. The service records each
    // ID with a hash of the element's markup: of the elements that share a key, each first gets the ID whose recorded
    // markup it still has, so adding or editing one of them doesn't move the IDs of the others.
    internal sealed class ConnectionIdKeys
    {
        private readonly bool _keepRecordedIds;
        private readonly HashSet<string> _used = new HashSet<string>(StringComparer.Ordinal);
        private readonly Dictionary<XamlDomObject, string> _keys = new Dictionary<XamlDomObject, string>();
        private readonly Dictionary<XamlDomObject, string> _hashes = new Dictionary<XamlDomObject, string>();
        private int _last;

        // keepRecordedIds: false for a build (number in document order, record the keys), true for the compiler service
        // (Ids holds what the build and earlier compiles recorded, and new keys are added to it). Ids' keys are
        // "<key>\t<hash of the element's markup>".
        public ConnectionIdKeys(Dictionary<string, int> ids, bool keepRecordedIds)
        {
            Ids = ids;
            _keepRecordedIds = keepRecordedIds;
            _last = ids.Count == 0 ? 0 : ids.Values.Max();
        }

        public Dictionary<string, int> Ids { get; }

        public int GetConnectionId(XamlDomObject domObject, int nextInDocumentOrder)
        {
            string key = KeyOf(domObject);
            // The same element can be collected twice (a template, as an element and as a scope root).
            for (int n = 2; !_used.Add(key); n++)
            {
                key = KeyOf(domObject) + "~" + n;
            }

            int id = nextInDocumentOrder;
            if (_keepRecordedIds)
            {
                string recorded = Ids.Keys.FirstOrDefault(k => KeyPart(k) == key);
                id = recorded == null ? ++_last : Ids[recorded];
                Ids.Remove(recorded ?? string.Empty);
            }
            Ids[key + "\t" + Hash(domObject)] = id;
            return id;
        }

        private string KeyOf(XamlDomObject domObject)
        {
            if (!_keys.TryGetValue(domObject, out string key))
            {
                XamlDomObject root = domObject;
                while (root.Parent?.Parent != null)
                {
                    root = root.Parent.Parent;
                }
                AddKeys(new[] { root }, string.Empty);
                key = _keys[domObject];
            }
            return key;
        }

        // Keys the elements of a scope (the page, or a template's content), then those in the templates of the scope.
        private void AddKeys(IEnumerable<XamlDomObject> roots, string scope)
        {
            var groups = new Dictionary<string, List<XamlDomObject>>(StringComparer.Ordinal);
            var templates = new List<XamlDomObject>();
            var pending = new Stack<XamlDomObject>(roots.Reverse());
            while (pending.Count > 0)
            {
                XamlDomObject domObject = pending.Pop();
                string key = scope + "/" + (domObject.Type + Signature(domObject)).Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
                if (!groups.TryGetValue(key, out List<XamlDomObject> group))
                {
                    groups[key] = group = new List<XamlDomObject>();
                }
                group.Add(domObject);
                if (domObject.Type.IsDerivedFromFrameworkTemplate())
                {
                    templates.Add(domObject);
                    continue;
                }
                foreach (XamlDomObject child in Children(domObject).Reverse())
                {
                    pending.Push(child);
                }
            }
            foreach (KeyValuePair<string, List<XamlDomObject>> group in groups)
            {
                // A build keys the elements of a key in document order ("@<n>"). The service gives each element the
                // recorded key with its markup, in that order. If as many elements as recorded keys are left, they were
                // edited: they take the keys in order. Otherwise elements were also added or removed, and the rest get new keys.
                var recorded = Ids.Keys.Where(k => _keepRecordedIds && BaseOf(KeyPart(k)) == group.Key)
                    .OrderBy(k => KeyPart(k).Length == group.Key.Length ? 0 : int.Parse(KeyPart(k).Substring(group.Key.Length + 1), System.Globalization.CultureInfo.InvariantCulture)).ToList();
                var keys = new string[group.Value.Count];
                for (int i = 0; i < keys.Length; i++)
                {
                    string match = recorded.FirstOrDefault(k => k.EndsWith("\t" + Hash(group.Value[i]), StringComparison.Ordinal));
                    if (match != null)
                    {
                        keys[i] = KeyPart(match);
                        recorded.Remove(match);
                    }
                }
                if (keys.Count(k => k == null) == recorded.Count)
                {
                    for (int i = 0, r = 0; i < keys.Length; i++)
                    {
                        keys[i] = keys[i] ?? KeyPart(recorded[r++]);
                    }
                }
                // A new key is one that no element and no recorded ID has.
                var taken = new HashSet<string>(keys.Where(k => k != null).Concat(recorded.Select(KeyPart)), StringComparer.Ordinal);
                for (int i = 0, n = 0; i < keys.Length; i++)
                {
                    for (; keys[i] == null; n++)
                    {
                        string key = n == 0 ? group.Key : group.Key + "@" + n;
                        keys[i] = taken.Add(key) ? key : null;
                    }
                    _keys[group.Value[i]] = keys[i];
                }
            }
            foreach (XamlDomObject template in templates)
            {
                AddKeys(Children(template), _keys[template]);
            }
        }

        private static IEnumerable<XamlDomObject> Children(XamlDomObject domObject)
        {
            return domObject.MemberNodes.SelectMany(m => m.Items.OfType<XamlDomObject>());
        }

        private static string KeyPart(string recorded)
        {
            return recorded.Split('\t')[0];
        }

        // A key without its "@<n>".
        private static string BaseOf(string key)
        {
            int at = key.LastIndexOf('@');
            return at > 0 && at < key.Length - 1 && key.Substring(at + 1).All(char.IsDigit) ? key.Substring(0, at) : key;
        }

        // A hash of the element's markup: its type, members and values, and its content's.
        private string Hash(XamlDomObject domObject)
        {
            if (!_hashes.TryGetValue(domObject, out string hash))
            {
                _hashes[domObject] = hash = XamlCompileHistory.Hash(domObject.Type + "(" + string.Join(";", domObject.MemberNodes.Select(m => m.Member.Name + "=" + Text(m))) + ")");
            }
            return hash;
        }

        private static string Signature(XamlDomObject domObject)
        {
            XamlMember nameProperty = domObject.Type.GetAliasedProperty(XamlLanguage.Name);
            var parts = new List<string>();
            foreach (XamlDomMember member in domObject.MemberNodes)
            {
                bool isTemplateTargetType = member.Member.Name == "TargetType" && domObject.Type.IsDerivedFromFrameworkTemplate();
                bool hasOnlyText = member.Items.All(i => i is XamlDomValue);
                // An event or an x:Bind adds members named after the ID, but the handler and the binding (path, converter,
                // FallbackValue) don't change their types, so editing them keeps the element's ID.
                if (member.Member.IsEvent || member.Items.Any(i => i is XamlDomObject o && DomHelper.IsBindExtension(o)))
                {
                    parts.Add(member.Member.Name);
                }
                else if (isTemplateTargetType || ((member.Member.IsDirective || member.Member == nameProperty) && hasOnlyText))
                {
                    parts.Add(member.Member.Name + "=" + Text(member));
                }
            }
            parts.Sort(StringComparer.Ordinal);
            return parts.Count == 0 ? string.Empty : "[" + string.Join(";", parts) + "]";
        }

        private static string Text(XamlDomMember member)
        {
            return string.Join(",", member.Items.Select(item =>
                item is XamlDomValue value ? Convert.ToString(value.Value, System.Globalization.CultureInfo.InvariantCulture) :
                item is XamlDomObject obj ? obj.Type.Name + "(" + string.Join(";", obj.MemberNodes.Select(m => m.Member.Name + "=" + Text(m))) + ")" :
                string.Empty));
        }
    }
}
