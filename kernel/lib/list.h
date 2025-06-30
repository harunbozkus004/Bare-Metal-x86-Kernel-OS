#pragma once
#include "core/panic.h"
#include "lib/types.h"

// Intrusive doubly linked list.  Objects embed a ListNode per list they can
// be on, so linking never allocates (important inside the scheduler and in
// interrupt handlers).
struct ListNode {
    ListNode* prev = nullptr;
    ListNode* next = nullptr;
    bool linked = false;
};

class RawList {
public:
    constexpr RawList() = default;
    bool empty() const { return head_ == nullptr; }
    size_t size() const { return size_; }
    ListNode* front() const { return head_; }
    ListNode* back() const { return tail_; }

    void push_back(ListNode* n) {
        ASSERT(!n->linked);
        n->prev = tail_;
        n->next = nullptr;
        if (tail_) tail_->next = n;
        else head_ = n;
        tail_ = n;
        n->linked = true;
        size_++;
    }

    void push_front(ListNode* n) {
        ASSERT(!n->linked);
        n->prev = nullptr;
        n->next = head_;
        if (head_) head_->prev = n;
        else tail_ = n;
        head_ = n;
        n->linked = true;
        size_++;
    }

    // Insert n before pos (pos == nullptr appends).
    void insert_before(ListNode* pos, ListNode* n) {
        if (!pos) return push_back(n);
        if (pos == head_) return push_front(n);
        ASSERT(!n->linked);
        n->prev = pos->prev;
        n->next = pos;
        pos->prev->next = n;
        pos->prev = n;
        n->linked = true;
        size_++;
    }

    void remove(ListNode* n) {
        ASSERT(n->linked);
        if (n->prev) n->prev->next = n->next;
        else head_ = n->next;
        if (n->next) n->next->prev = n->prev;
        else tail_ = n->prev;
        n->prev = n->next = nullptr;
        n->linked = false;
        size_--;
    }

    ListNode* pop_front() {
        ListNode* n = head_;
        if (n) remove(n);
        return n;
    }

private:
    ListNode* head_ = nullptr;
    ListNode* tail_ = nullptr;
    size_t size_ = 0;
};

template <typename T, ListNode T::*Node>
class IntrusiveList {
public:
    constexpr IntrusiveList() = default;
    bool empty() const { return list_.empty(); }
    size_t size() const { return list_.size(); }
    T* front() const { return owner(list_.front()); }
    void push_back(T* t) { list_.push_back(&(t->*Node)); }
    void push_front(T* t) { list_.push_front(&(t->*Node)); }
    void insert_before(T* pos, T* t) { list_.insert_before(pos ? &(pos->*Node) : nullptr, &(t->*Node)); }
    void remove(T* t) { list_.remove(&(t->*Node)); }
    T* pop_front() { return owner(list_.pop_front()); }
    static T* next(T* t) { return owner((t->*Node).next); }

    struct Iterator {
        ListNode* n;
        T* operator*() const { return owner(n); }
        Iterator& operator++() {
            n = n->next;
            return *this;
        }
        bool operator!=(const Iterator& o) const { return n != o.n; }
    };
    Iterator begin() const { return {list_.front()}; }
    Iterator end() const { return {nullptr}; }

    static T* owner(ListNode* n) {
        if (!n) return nullptr;
        // offsetof() for a member pointer, computed on a dummy non-null address.
        constexpr uintptr_t base = 0x1000;
        uintptr_t off = reinterpret_cast<uintptr_t>(&(reinterpret_cast<T*>(base)->*Node)) - base;
        return reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(n) - off);
    }

private:
    RawList list_;
};
