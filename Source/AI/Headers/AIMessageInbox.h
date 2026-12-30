/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_AI_MESSAGE_INBOX_H_
#define DVD_AI_MESSAGE_INBOX_H_

namespace Divide::AI
{
    using AIMessageID = U8; ///< scene dependent message list

    struct AIMessage
    {
        std::any _content;
        /// The receiver looks the sender up with AIEntity::FindLiveEntity when it handles the message, so a destroyed sender is skipped
        I64 _senderGUID{ -1 };
        AIMessageID _type{};
    };

    struct AIMessageInboxTraits : moodycamel::ConcurrentQueueDefaultTraits
    {
        static constexpr size_t BLOCK_SIZE = 8u;
        static constexpr size_t IMPLICIT_INITIAL_INDEX_SIZE = 4u;
        static constexpr size_t INITIAL_IMPLICIT_PRODUCER_HASH_SIZE = 4u;
    };

    /// Messages arrive from other entities' worker tasks. The owning entity drains them on its own task.
    /// Every AI entity owns one, so the queue starts empty and grows in small blocks.
    class AIMessageInbox final
    {
      public:
        void push( AIMessage&& message )
        {
            DIVIDE_EXPECTED_CALL( _queue.enqueue( MOV( message ) ) );
        }

        /// Only the owning entity's task may call this. The batch is taken out of the queue before any handler runs,
        /// so messages pushed from inside a handler wait for the next drain.
        template<typename Handler>
        void drain( Handler&& handler )
        {
            size_t remaining = _queue.size_approx();
            AIMessage message{};
            while ( remaining-- > 0u && _queue.try_dequeue( message ) )
            {
                _batch.push_back( MOV( message ) );
            }

            for ( const AIMessage& batched : _batch )
            {
                handler( batched );
            }
            _batch.clear();
        }

        [[nodiscard]] size_t sizeApprox() const noexcept
        {
            return _queue.size_approx();
        }

      private:
        moodycamel::ConcurrentQueue<AIMessage, AIMessageInboxTraits> _queue{ 0u };
        /// Reused between drains so a steady message rate does not allocate every tick
        vector<AIMessage> _batch;
    };

} // namespace Divide::AI

#endif //DVD_AI_MESSAGE_INBOX_H_
