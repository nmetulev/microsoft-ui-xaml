// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#pragma once

#include <atomic>
#include <cstdint>

// The app's types can change while it runs (for example, a .NET code update adds a type or a property). The exported
// XamlNotifyTypesChanged bumps this counter. The parser's type and property caches remember the value they were
// filled under and forget their "not found" entries when it changes. Each UI thread refreshes its own caches on its
// next lookup, so no thread touches another thread's caches.
//
// The counter is inline so the parser, which also ships in binaries without the rest (GenXbf), can read it without
// linking anything.
namespace XamlMarkupUpdate
{
    inline std::atomic<std::uint32_t> g_typeCacheGeneration{ 0 };
}
