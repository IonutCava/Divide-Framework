// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide
{
    enum class GPUAdapterType : U8
    {
        DISCRETE = 0,
        INTEGRATED,
        VIRTUAL,
        CPU,
        OTHER,
        COUNT
    };

    enum class GPUAdapterSupport : U8
    {
        SUPPORTED = 0,
        API_VERSION,
        MISSING_EXTENSION,
        MISSING_FEATURES,
        NO_PRESENTATION,
        OTHER_REQUIREMENT,
        COUNT
    };

    enum class GPUPreferenceOutcome : U8
    {
        AUTOMATIC = 0,
        MATCHED_UUID,
        MATCHED_NAME,
        UNSUPPORTED,
        NOT_FOUND,
        COUNT
    };

    namespace Names
    {
        static constexpr const char* gpuAdapterType[] = {
            "discrete", "integrated", "virtual", "cpu", "other", "UNKNOWN"
        };

        static constexpr const char* gpuAdapterSupport[] = {
            "supported", "api_version", "missing_extension", "missing_features", "no_presentation", "other_requirement", "UNKNOWN"
        };

        static constexpr const char* gpuPreferenceOutcome[] = {
            "automatic", "matched_uuid", "matched_name", "unsupported", "not_found", "UNKNOWN"
        };
    }

    static_assert( std::size( Names::gpuAdapterType ) == to_base( GPUAdapterType::COUNT ) + 1u, "GPUAdapterType name mismatch" );
    static_assert( std::size( Names::gpuAdapterSupport ) == to_base( GPUAdapterSupport::COUNT ) + 1u, "GPUAdapterSupport name mismatch" );
    static_assert( std::size( Names::gpuPreferenceOutcome ) == to_base( GPUPreferenceOutcome::COUNT ) + 1u, "GPUPreferenceOutcome name mismatch" );

    struct GPUAdapterInfo
    {
        string _name;
        /// What failed when _support != SUPPORTED: an extension name, a feature group or a version, for display only
        string _supportDetail;
        U64 _deviceLocalBytes{ 0u };
        /// Lowercase hex device UUID, 32 characters
        std::array<char, 33> _uuid{};
        U32 _apiVersion{ 0u };
        GPUAdapterType _type{ GPUAdapterType::OTHER };
        GPUAdapterSupport _support{ GPUAdapterSupport::OTHER_REQUIREMENT };

        [[nodiscard]] bool supported() const noexcept { return _support == GPUAdapterSupport::SUPPORTED; }
        [[nodiscard]] std::string_view uuid() const noexcept { return std::string_view{ _uuid.data() }; }
    };

    inline constexpr size_t INVALID_GPU_ADAPTER_INDEX = SIZE_MAX;

    struct GPUAdapterChoice
    {
        size_t _index{ INVALID_GPU_ADAPTER_INDEX };
        GPUPreferenceOutcome _outcome{ GPUPreferenceOutcome::AUTOMATIC };
    };

    struct GPUSelectionState
    {
        vector<GPUAdapterInfo> _adapters;
        string _preferredUUID;
        string _preferredName;
        size_t _activeIndex{ INVALID_GPU_ADAPTER_INDEX };
        /// The adapter the automatic ranking picks, shown next to the "Automatic" entry
        size_t _automaticIndex{ INVALID_GPU_ADAPTER_INDEX };
        GPUPreferenceOutcome _outcome{ GPUPreferenceOutcome::AUTOMATIC };
    };

    [[nodiscard]] constexpr U8 GPUAdapterTypeRank( const GPUAdapterType type ) noexcept
    {
        switch ( type )
        {
            case GPUAdapterType::DISCRETE:   return 4u;
            case GPUAdapterType::INTEGRATED: return 3u;
            case GPUAdapterType::VIRTUAL:    return 2u;
            case GPUAdapterType::CPU:        return 1u;
            default:                         return 0u;
        }
    }

    /// True if 'candidate' ranks above 'current': device type, then device-local memory, then API version.
    /// Equal adapters keep enumeration order.
    [[nodiscard]] constexpr bool GPUAdapterRanksAbove( const GPUAdapterInfo& candidate, const GPUAdapterInfo& current ) noexcept
    {
        const U8 candidateRank = GPUAdapterTypeRank( candidate._type );
        const U8 currentRank = GPUAdapterTypeRank( current._type );
        if ( candidateRank != currentRank )
        {
            return candidateRank > currentRank;
        }
        if ( candidate._deviceLocalBytes != current._deviceLocalBytes )
        {
            return candidate._deviceLocalBytes > current._deviceLocalBytes;
        }
        return candidate._apiVersion > current._apiVersion;
    }

    [[nodiscard]] constexpr char LowercaseHexDigit( const char digit ) noexcept
    {
        constexpr const char* lowercase = "abcdef";
        return digit >= 'A' && digit <= 'F' ? lowercase[digit - 'A'] : digit;
    }

    [[nodiscard]] constexpr bool GPUUUIDEquals( const std::string_view lhs, const std::string_view rhs ) noexcept
    {
        if ( lhs.size() != rhs.size() )
        {
            return false;
        }
        for ( size_t i = 0u; i < lhs.size(); ++i )
        {
            if ( LowercaseHexDigit( lhs[i] ) != LowercaseHexDigit( rhs[i] ) )
            {
                return false;
            }
        }
        return true;
    }

    /// Resolves the saved GPU choice against the adapter list. See docs/architecture/gpu-resources.md#gpu-selection.
    [[nodiscard]] inline GPUAdapterChoice PickGPUAdapter( const std::span<const GPUAdapterInfo> adapters,
                                                          const std::string_view preferredUUID,
                                                          const std::string_view preferredName ) noexcept
    {
        const auto bestMatching = [&adapters]( const auto& predicate ) noexcept
        {
            size_t best = INVALID_GPU_ADAPTER_INDEX;
            for ( size_t i = 0u; i < adapters.size(); ++i )
            {
                if ( adapters[i].supported() && predicate( adapters[i] ) &&
                     ( best == INVALID_GPU_ADAPTER_INDEX || GPUAdapterRanksAbove( adapters[i], adapters[best] ) ) )
                {
                    best = i;
                }
            }
            return best;
        };

        const size_t automatic = bestMatching( []( const GPUAdapterInfo& ) noexcept { return true; } );
        if ( preferredUUID.empty() && preferredName.empty() )
        {
            return { automatic, GPUPreferenceOutcome::AUTOMATIC };
        }

        const auto uuidMatches = [preferredUUID]( const GPUAdapterInfo& adapter ) noexcept
        {
            return !preferredUUID.empty() && GPUUUIDEquals( adapter.uuid(), preferredUUID );
        };
        const auto nameMatches = [preferredName]( const GPUAdapterInfo& adapter ) noexcept
        {
            return !preferredName.empty() && std::string_view{ adapter._name.c_str() } == preferredName;
        };

        if ( const size_t byUUID = bestMatching( uuidMatches ); byUUID != INVALID_GPU_ADAPTER_INDEX )
        {
            return { byUUID, GPUPreferenceOutcome::MATCHED_UUID };
        }
        if ( const size_t byName = bestMatching( nameMatches ); byName != INVALID_GPU_ADAPTER_INDEX )
        {
            return { byName, GPUPreferenceOutcome::MATCHED_NAME };
        }

        for ( const GPUAdapterInfo& adapter : adapters )
        {
            if ( uuidMatches( adapter ) || nameMatches( adapter ) )
            {
                return { automatic, GPUPreferenceOutcome::UNSUPPORTED };
            }
        }
        return { automatic, GPUPreferenceOutcome::NOT_FOUND };
    }

    [[nodiscard]] constexpr bool GPUPreferenceHonoured( const GPUPreferenceOutcome outcome ) noexcept
    {
        return outcome != GPUPreferenceOutcome::UNSUPPORTED && outcome != GPUPreferenceOutcome::NOT_FOUND;
    }
}
