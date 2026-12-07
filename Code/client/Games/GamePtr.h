#pragma once

#include <utility>

template <class T> struct GamePtr
{
    GamePtr()
        : m_pPointer(nullptr)
    {
    }

    GamePtr(T* apPointer)
        : m_pPointer(apPointer)
    {
        if (m_pPointer)
            m_pPointer->handleRefObject.IncRef();
    }

    GamePtr(const GamePtr<T>& acRhs)
        : m_pPointer(acRhs.m_pPointer)
    {
        if (m_pPointer)
            m_pPointer->handleRefObject.IncRef();
    }

    GamePtr(GamePtr<T>&& aRhs) noexcept
        : m_pPointer(std::exchange(aRhs.m_pPointer, nullptr))
    {
    }

    GamePtr& operator=(const GamePtr<T>& acRhs)
    {
        Release();

        m_pPointer = acRhs.m_pPointer;

        if (m_pPointer)
            m_pPointer->handleRefObject.IncRef();

        return *this;
    }

    GamePtr& operator=(T* apPointer)
    {
        Release();

        m_pPointer = apPointer;

        if (m_pPointer)
            m_pPointer->handleRefObject.IncRef();

        return *this;
    }

    GamePtr& operator=(GamePtr<T>&& aRhs)
    {
        std::swap(m_pPointer, aRhs.m_pPointer);

        return *this;
    }

    T* operator->() { return m_pPointer; }

    T* operator*() { return m_pPointer; }

    operator T*() { return m_pPointer; }

    ~GamePtr() { Release(); }

    void Release()
    {
        if (m_pPointer)
            m_pPointer->handleRefObject.DecRefHandle();

        m_pPointer = nullptr;
    }

private:
    T* m_pPointer;
};
