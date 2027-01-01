#include "Headers/NetworkPacket.h"

namespace Divide::Networking
{
    namespace
    {
        struct PacketRule
        {
            size_t _maxBodyBytes = Config::Networking::MAX_PACKET_BODY_BYTES;
            OPCodes _opCode      = OPCodes::COUNT;
            PacketSender _sender = PacketSender::ANY;
        };

        constexpr std::array ENGINE_PACKETS
        {
            PacketRule{ ._opCode = OPCodes::SMSG_ACCEPT,        ._sender = PacketSender::SERVER },
            PacketRule{ ._opCode = OPCodes::SMSG_DENY,          ._sender = PacketSender::SERVER },
            PacketRule{ ._opCode = OPCodes::CMSG_ALL,           ._sender = PacketSender::CLIENT },
            PacketRule{ ._opCode = OPCodes::MSG_NOP,            ._sender = PacketSender::ANY },
            PacketRule{ ._opCode = OPCodes::CMSG_HEARTBEAT,     ._sender = PacketSender::CLIENT },
            PacketRule{ ._opCode = OPCodes::CMSG_PING,          ._sender = PacketSender::CLIENT },
            PacketRule{ ._opCode = OPCodes::SMSG_PONG,          ._sender = PacketSender::SERVER },
            PacketRule{ ._opCode = OPCodes::SMSG_MSG,           ._sender = PacketSender::SERVER },
            PacketRule{ ._opCode = OPCodes::CMSG_ENTITY_UPDATE, ._sender = PacketSender::CLIENT },
            PacketRule{ ._opCode = OPCodes::SMSG_ENTITY_UPDATE, ._sender = PacketSender::SERVER },
            PacketRule{ ._opCode = OPCodes::CMSG_REQUEST_FILE,  ._sender = PacketSender::CLIENT },
            PacketRule{ ._maxBodyBytes = Config::Networking::MAX_FILE_PACKET_BODY_BYTES, ._opCode = OPCodes::SMSG_SEND_FILE, ._sender = PacketSender::SERVER }
        };

        [[nodiscard]] consteval bool IsIndexedByOpCode()
        {
            for ( size_t i = 0u; i < ENGINE_PACKETS.size(); ++i )
            {
                if ( to_base( ENGINE_PACKETS[i]._opCode ) != i )
                {
                    return false;
                }
            }
            return ENGINE_PACKETS.size() == to_base( OPCodes::COUNT );
        }
        static_assert( IsIndexedByOpCode(), "Every engine opcode needs a rule, in opcode order" );
        static_assert( to_base( OPCodes::COUNT ) <= Config::Networking::FIRST_GAME_OPCODE );

        /// One word per opcode, so that network threads can read a rule while another thread adds one
        constexpr U32 SENDER_SHIFT        = 24u;
        constexpr U32 MAX_BODY_BYTES_MASK = ( 1u << SENDER_SHIFT ) - 1u;
        static_assert( Config::Networking::MAX_PACKET_BODY_BYTES <= MAX_BODY_BYTES_MASK );

        /// Zero is an unregistered opcode. Constant initialised, so that other files can register from their static initialisers
        constinit std::array<std::atomic<U32>, Config::Networking::MAX_GAME_OPCODES> g_gamePackets{};
    }

    bool RegisterGamePacket( const U16 opCode, const PacketSender sender, const size_t maxBodyBytes ) noexcept
    {
        if ( opCode < Config::Networking::FIRST_GAME_OPCODE ||
             to_size( opCode - Config::Networking::FIRST_GAME_OPCODE ) >= Config::Networking::MAX_GAME_OPCODES ||
             maxBodyBytes > Config::Networking::MAX_PACKET_BODY_BYTES )
        {
            return false;
        }

        const U32 rule = to_U32( to_base( sender ) ) << SENDER_SHIFT | to_U32( maxBodyBytes );
        U32 previous   = 0u;
        return g_gamePackets[opCode - Config::Networking::FIRST_GAME_OPCODE].compare_exchange_strong( previous, rule ) || previous == rule;
    }

    std::optional<size_t> MaxPacketBodyBytes( const OPCodes opCode, const PacketSender sender ) noexcept
    {
        const auto canSend = [sender]( const U32 allowed ) { return ( allowed & to_base( sender ) ) != 0u; };

        const size_t index = to_base( opCode );
        if ( index < ENGINE_PACKETS.size() )
        {
            const PacketRule& rule = ENGINE_PACKETS[index];
            return canSend( to_base( rule._sender ) ) ? std::optional<size_t>{ rule._maxBodyBytes } : std::nullopt;
        }

        const size_t gameIndex = index - Config::Networking::FIRST_GAME_OPCODE;
        if ( index < Config::Networking::FIRST_GAME_OPCODE || gameIndex >= g_gamePackets.size() )
        {
            return std::nullopt;
        }
        const U32 rule = g_gamePackets[gameIndex].load();
        return canSend( rule >> SENDER_SHIFT ) ? std::optional<size_t>{ rule & MAX_BODY_BYTES_MASK } : std::nullopt;
    }
} //namespace Divide::Networking
