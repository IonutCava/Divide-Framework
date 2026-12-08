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
    class AIEntity;
    enum class AIMsg : U8; ///< scene dependent message list

    struct AIMessage
    {
        std::any _content;
        AIEntity* _sender{ nullptr };
        AIMsg _type{};
    };

    /// Messages arrive from other entities' worker tasks. The owning entity drains them on its own task.
    class AIMessageInbox final
    {
      public:
        void push( AIMessage&& message )
        {
            DIVIDE_EXPECTED_CALL( _queue.enqueue( MOV( message ) ) );
        }

        template<typename Handler>
        void drain( Handler&& handler )
        {
            AIMessage message{};
            while ( _queue.try_dequeue( message ) )
            {
                handler( message );
            }
        }

        [[nodiscard]] size_t sizeApprox() const noexcept
        {
            return _queue.size_approx();
        }

      private:
        moodycamel::ConcurrentQueue<AIMessage> _queue;
    };

} // namespace Divide::AI

#endif //DVD_AI_MESSAGE_INBOX_H_
