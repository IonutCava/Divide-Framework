// Copyright (c) 2026 DIVIDE-Studio

#pragma once


namespace Divide
{
    class OutputLogQueue
    {
    public:
        static constexpr size_t CAPACITY = 1024u;
        /// Inline text storage per entry, including the terminator. Longer console lines are truncated.
        static constexpr size_t TEXT_CAPACITY = 512u;
        static constexpr size_t MAX_TEXT_LENGTH = TEXT_CAPACITY - 1u;
        static constexpr std::string_view TRUNCATION_MARKER = " [...]";

        /// Entries keep their text inline, so queuing, dequeuing and copying them never allocates.
        struct Entry
        {
            Str<TEXT_CAPACITY> _text{};
            Console::EntryType _type{ Console::EntryType::INFO };
        };

        /// Copies at most MAX_TEXT_LENGTH characters. A truncated line ends with TRUNCATION_MARKER,
        /// followed by a newline if the source line ended with one.
        static void AssignText(Entry& entryInOut, const std::string_view text)
        {
            if (text.size() <= MAX_TEXT_LENGTH)
            {
                entryInOut._text.assign(text.data(), text.size());
                return;
            }

            const bool newline = text.back() == '\n';
            const size_t kept = MAX_TEXT_LENGTH - TRUNCATION_MARKER.size() - (newline ? 1u : 0u);
            entryInOut._text.assign(text.data(), kept);
            entryInOut._text.append(TRUNCATION_MARKER.data(), TRUNCATION_MARKER.size());
            if (newline)
            {
                entryInOut._text.push_back('\n');
            }
        }

        /// Safe from any thread. A full queue overwrites its oldest entry.
        void push(const Console::OutputEntry& entry)
        {
            Entry queued{};
            queued._type = entry._type;
            AssignText(queued, std::string_view{ entry._text.c_str(), entry._text.length() });

            const LockGuard<Mutex> lock( _lock );
            Buffer& pending = _buffers[_pendingIndex];
            if (pending._count < CAPACITY)
            {
                pending._entries[(pending._head + pending._count) % CAPACITY] = std::move(queued);
                ++pending._count;
            }
            else
            {
                pending._entries[pending._head] = std::move(queued);
                pending._head = (pending._head + 1u) % CAPACITY;
            }
            _pendingCount.store(pending._count, std::memory_order_release);
        }

        /// Single consumer. Passes the entries pushed since the last drain to consume, oldest first,
        /// without holding the producer lock.
        template<typename Consumer>
        size_t drain(Consumer&& consume)
        {
            if (_pendingCount.load(std::memory_order_acquire) == 0u)
            {
                return 0u;
            }

            const Buffer* drained = nullptr;
            {
                const LockGuard<Mutex> lock( _lock );
                drained = &_buffers[_pendingIndex];
                _pendingIndex ^= 1u;
                _buffers[_pendingIndex]._head = 0u;
                _buffers[_pendingIndex]._count = 0u;
                _pendingCount.store(0u, std::memory_order_release);
            }

            for (size_t i = 0u; i < drained->_count; ++i)
            {
                consume(drained->_entries[(drained->_head + i) % CAPACITY]);
            }
            return drained->_count;
        }

        void clear()
        {
            const LockGuard<Mutex> lock( _lock );
            Buffer& pending = _buffers[_pendingIndex];
            pending._head = 0u;
            pending._count = 0u;
            _pendingCount.store(0u, std::memory_order_release);
        }

    private:
        struct Buffer
        {
            Buffer() : _entries( CAPACITY ) {}

            vector<Entry> _entries;
            size_t _head{ 0u };
            size_t _count{ 0u };
        };

        Mutex _lock;
        std::array<Buffer, 2u> _buffers;
        size_t _pendingIndex{ 0u };
        std::atomic<size_t> _pendingCount{ 0u };
    };
}
