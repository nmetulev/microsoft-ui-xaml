// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#pragma once
#include "TypeTableStructs.h"
#include "TypeNamePtr.h"
#include <atomic>

class CCustomClassInfo : public CClassInfo
{
    friend class CClassInfo;

public:
    static _Check_return_ HRESULT Create(
        _In_ KnownNamespaceIndex eNamespaceIndex,
        _In_ const CClassInfo* pBaseType,
        _In_ KnownTypeIndex eTypeIndex,
        _In_ MetaDataTypeInfoFlags eTypeFlags,
        _In_ xaml_markup::IXamlType* pXamlType,
        _In_ const xstring_ptr_view& strName,
        _In_ const xstring_ptr_view& strFullName,
        _In_ bool isBindable,
        _In_ KnownTypeIndex boxedTypeIndex,
        _Outptr_ CCustomClassInfo** ppType);

    xaml_markup::IXamlType* GetXamlTypeNoRef() const
    {
        return m_spXamlType.Get();
    }

    bool IsBindable() const
    {
        return m_isBindable;
    }

    void UpdateContentPropertyIndex(KnownPropertyIndex index)
    {
        m_nContentPropertyIndex = index;
    }

    bool RepresentsBoxedType() const;

    const CClassInfo* GetBoxedType() const;

    void Invalidate()
    {
        m_spXamlType = nullptr;
    }

    // Markup updates: an entry MetadataAPI::ImportUnknownClassInfo made because no provider knew the name, i.e. a
    // cached "not found". These are the names forgotten when a tool says types changed.
    bool IsUnresolved() const
    {
        return m_isUnresolved;
    }

    void MarkUnresolved()
    {
        m_isUnresolved = true;
    }

    // Markup updates: the type's code can have changed (new members). The next member lookup that finds nothing asks
    // the metadata provider for the type again (MetadataAPI::RefreshChangedCustomType). Any UI thread can read the
    // flag without a lock. MarkChanged and ReplaceXamlType run with the metadata storage lock held.
    void MarkChanged()
    {
        m_changed.store(true, std::memory_order_release);
    }

    bool IsChanged() const
    {
        return m_changed.load(std::memory_order_acquire);
    }

    // Swaps in the provider's current description of this type, and returns the previous one. The caller keeps the
    // previous one alive, because callers of GetXamlTypeNoRef on other threads hold no reference to it. A null
    // xamlType keeps the current one.
    ctl::ComPtr<xaml_markup::IXamlType> ReplaceXamlType(_In_opt_ xaml_markup::IXamlType* xamlType)
    {
        m_changed.store(false, std::memory_order_release);
        ctl::ComPtr<xaml_markup::IXamlType> previous = m_spXamlType;
        if (xamlType != nullptr)
        {
            m_spXamlType = xamlType;
        }
        return previous;
    }

    const xstring_ptr& GetFullNameStorage() const
    {
        return m_strFullName;
    }

private:
    CCustomClassInfo() = default;

    ctl::ComPtr<xaml_markup::IXamlType>       m_spXamlType;
    xstring_ptr                                             m_strName;
    xstring_ptr                                             m_strFullName;
    KnownPropertyIndex                                      m_nContentPropertyIndex;
    KnownTypeIndex                                          m_boxedTypeIndex;
    KnownNamespaceIndex                                     m_nNamespaceIndex;
    bool                                                    m_isBindable{};
    bool                                                    m_isUnresolved{};
    std::atomic<bool>                                       m_changed{ false };
};
