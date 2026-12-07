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

        void push(const Console::OutputEntry& entry)
        {
            Entry queued{};
            queued._type = entry._type;
            AssignText(queued, std::string_view{ entry._text.c_str(), entry._text.length() });

            // Reserve the slot before publishing so a concurrent drain can never subtract more than was added.
            const size_t previous = _count.fetch_add(1u, std::memory_order_relaxed);
            _queue.enqueue(queued);
            if (previous >= CAPACITY)
            {
                if (_queue.try_dequeue(queued))
                {
                    _count.fetch_sub(1u, std::memory_order_relaxed);
                }
            }
        }

        template<typename Consumer>
        size_t drain(Consumer&& consume)
        {
            if (_count.load(std::memory_order_relaxed) == 0u)
            {
                return 0u;
            }

            size_t count = 0u;
            while (_queue.try_dequeue(_drained))
            {
                consume(_drained);
                ++count;
            }
            _count.fetch_sub(count, std::memory_order_relaxed);
            return count;
        }

        void clear()
        {
            auto ret = drain([](const Entry&) noexcept {});
            DIVIDE_UNUSED(ret);
        }

    private:
        moodycamel::ConcurrentQueue<Entry> _queue;
        Entry _drained{};
        std::atomic<size_t> _count{ 0u };
    };
}
