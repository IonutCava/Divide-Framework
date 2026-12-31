

#include "Headers/Scene.h"
#include "Headers/SceneInput.h"
#include "Headers/PhysicsPlayTools.h"

#include "Core/Headers/PlatformContext.h"
#include "Platform/Input/Headers/InputHandler.h"

namespace Divide
{

    void PressReleaseActionCbks::from( const PressReleaseActions& actions, const InputActionList& actionList )
    {

        _entries.reserve( actions.entries().size() );
        for ( const PressReleaseActions::Entry& entry : actions.entries() )
        {
            Entry& newEntry = _entries.emplace_back();
            newEntry._actions[to_base( PressReleaseActions::Action::PRESS )].reserve( entry.pressIDs().size() );
            newEntry._actions[to_base( PressReleaseActions::Action::RELEASE )].reserve( entry.releaseIDs().size() );
            newEntry._modifiers.assign( entry.modifiers().begin(), entry.modifiers().end() );

            for ( const U16 id : entry.pressIDs() )
            {
                newEntry._actions[to_base( PressReleaseActions::Action::PRESS )].push_back( actionList.getInputAction( id )._action );
            }
            for ( const U16 id : entry.releaseIDs() )
            {
                newEntry._actions[to_base( PressReleaseActions::Action::RELEASE )].push_back( actionList.getInputAction( id )._action );
            }
        }
    }

    const PressReleaseActionCbks* InputBindingCache::findKey( const Input::KeyCode key ) const
    {
        const KeyCache::const_iterator it = _live._keys.find( key );
        return it != std::cend( _live._keys ) ? &it->second : nullptr;
    }

    const PressReleaseActionCbks* InputBindingCache::findMouse( const Input::MouseButton button ) const
    {
        const MouseCache::const_iterator it = _live._mice.find( button );
        return it != std::cend( _live._mice ) ? &it->second : nullptr;
    }

    const PressReleaseActionCbks* InputBindingCache::findJoystick( const Input::Joystick device, const JoystickMapKey& key ) const
    {
        const JoystickCache::const_iterator itDevice = _live._joysticks.find( to_base( device ) );
        if ( itDevice == std::cend( _live._joysticks ) )
        {
            return nullptr;
        }

        const JoystickCacheEntry::const_iterator it = itDevice->second.find( key );
        return it != std::cend( itDevice->second ) ? &it->second : nullptr;
    }

    // Each resolve builds the entry before it touches the cache, so a callback copy that flushes cannot leave a partial entry behind
    const PressReleaseActionCbks* InputBindingCache::resolveKey( const Input::KeyCode key, const PressReleaseActions& actions, const InputActionList& actionList )
    {
        PressReleaseActionCbks cbks;
        cbks.from( actions, actionList );
        return &_live._keys.emplace( key, MOV( cbks ) ).first->second;
    }

    const PressReleaseActionCbks* InputBindingCache::resolveMouse( const Input::MouseButton button, const PressReleaseActions& actions, const InputActionList& actionList )
    {
        PressReleaseActionCbks cbks;
        cbks.from( actions, actionList );
        return &_live._mice.emplace( button, MOV( cbks ) ).first->second;
    }

    const PressReleaseActionCbks* InputBindingCache::resolveJoystick( const Input::Joystick device, const JoystickMapKey& key, const PressReleaseActions& actions, const InputActionList& actionList )
    {
        PressReleaseActionCbks cbks;
        cbks.from( actions, actionList );
        return &_live._joysticks[to_base( device )].emplace( key, MOV( cbks ) ).first->second;
    }

    void InputBindingCache::beginDispatch() noexcept
    {
        ++_dispatchDepth;
    }

    void InputBindingCache::endDispatch()
    {
        DIVIDE_ASSERT( _dispatchDepth > 0u );

        if ( --_dispatchDepth == 0u )
        {
            _retired.clear();
        }
    }

    void InputBindingCache::flush()
    {
        if ( _dispatchDepth > 0u )
        {
            _retired.push_back( MOV( _live ) );
            _live = Caches{};
            return;
        }

        _live._keys.clear();
        _live._mice.clear();
        _live._joysticks.clear();
    }

    size_t InputBindingCache::retiredCount() const noexcept
    {
        return _retired.size();
    }

    bool PressReleaseActionCbks::Entry::modifiersHeld( const U16 modifierMask ) const noexcept
    {
        for ( const Input::KeyCode modifier : _modifiers )
        {
            if ( ( modifierMask & Input::KeyModifierForKey( modifier ) ) == 0u )
            {
                return false;
            }
        }
        return true;
    }

    bool PressReleaseActionCbks::run( const InputParams& params,
                                      const U16 modifierMask,
                                      const bool onPress,
                                      const Input::DeviceBindings* bindings ) const
    {
        const PlayerIndex player = bindings != nullptr
                                       ? bindings->playerForDevice( params._deviceType, params._deviceIndex )
                                       : Input::DeviceBindings::NO_PLAYER;
        const bool wasLive = bindings != nullptr && bindings->isPlayerLive( player );
        const auto playerChanged = [bindings, &params, player, wasLive]()
        {
            // With no live player every device resolves to player 0, also after player 0 left
            return bindings != nullptr &&
                   (bindings->playerForDevice( params._deviceType, params._deviceIndex ) != player ||
                    (wasLive && !bindings->isPlayerLive( player )));
        };

        for ( const Entry& entry : _entries )
        {
            if ( !entry.modifiersHeld( modifierMask ) )
            {
                continue;
            }

            const auto& actions = entry._actions[to_base( onPress ? PressReleaseActions::Action::PRESS
                                                                  : PressReleaseActions::Action::RELEASE )];
            if ( !actions.empty() )
            {
                for ( const auto& action : actions )
                {
                    action( params );
                    if ( playerChanged() )
                    {
                        break;
                    }
                }

                return true;
            }
        }

        return false;
    }

    SceneInput::SceneInput( Scene& parentScene )
        : _parentScene( parentScene )
    {
    }

    void SceneInput::onSetActive()
    {
        // Neither removed devices nor released keys and sticks reach a scene while it is inactive
        _deviceBindings.unbindClosedGamepads( _parentScene.context().input().gamepads() );
        releaseHeldMovement();

        processInput(true);
    }

    void SceneInput::onRemoveActive()
    {
        processInput(false);
    }

    void SceneInput::onPlayerAdd( const U8 index )
    {
        const PlayerIndex previousMousePlayer = mousePlayer();
        _deviceBindings.addPlayer( index );
        releaseHeldMovement();
        endMouseGestures( previousMousePlayer );
    }

    void SceneInput::onPlayerRemove( const U8 index )
    {
        _deviceBindings.removePlayer( index );
        releaseHeldMovement();
    }

    PlayerIndex SceneInput::getPlayerIndexForDevice( const Input::InputDeviceType deviceType, const U32 deviceIndex ) const
    {
        const PlayerIndex player = _deviceBindings.playerForDevice( deviceType, deviceIndex );
        return player == Input::DeviceBindings::NO_PLAYER ? PlayerIndex{ 0u } : player;
    }

    bool SceneInput::handleCallbacks( const PressReleaseActionCbks* cbks,
                                      const InputParams& params,
                                      const U16 modifierMask,
                                      const bool onPress )
    {
        if ( cbks == nullptr )
        {
            return false;
        }

        _bindingCache.beginDispatch();
        SCOPE_EXIT
        {
            _bindingCache.endDispatch();
        };

        return cbks->run( params, modifierMask, onPress, &_deviceBindings );
    }

    bool SceneInput::onKeyInternal( Input::KeyEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        InputParams params(argInOut._deviceType,
                           argInOut._deviceIndex,
                           to_base(argInOut._key));
        params._modMask = argInOut._modMask;

        return handleCallbacks( getKeyMapping( argInOut._key ), params, argInOut._modMask, argInOut._state == Input::InputState::PRESSED );
    }

    bool SceneInput::onMouseMovedInternal( Input::MouseMoveEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        const PlayerIndex idx = getPlayerIndexForDevice( argInOut._deviceType, argInOut._deviceIndex );
        SceneStatePerPlayer& state = _parentScene.state()->playerState( idx );

        if ( argInOut._wheelEvent && _parentScene.physicsToolsOwnMouse( idx ) )
        {
            _parentScene.physicsPlayTools()->player( idx ).wheel( argInOut.state().Wheel.yTicks );
            state._zoom.reset();
        }
        else if (argInOut._wheelEvent )
        {
            const I32 wheel = argInOut.state().Wheel.yTicks;
            if ( wheel == 0 )
            {
                state._zoom.reset();
            }
            else
            {
                const U8 speed = std::abs(wheel) > 1 ? 255u : 128u;
                state._zoom.push( { speed, wheel > 0 ? MoveDirection::POSITIVE : MoveDirection::NEGATIVE} );
            } 
        }
        else if ( _parentScene.cameraLookLock().isLocked( idx ) )
        {
            const I32 xRel = argInOut.state().X.rel;
            const I32 yRel = argInOut.state().Y.rel;

            if ( xRel == 0 )
            {
                state._angleLR.reset();
            }
            else
            {
                const U8 speed = std::abs(xRel) > 1 ? 255u : 192u;
                state._angleLR.push( {speed, xRel > 0 ? MoveDirection::POSITIVE : MoveDirection::NEGATIVE} );
            }

            if ( yRel == 0 )
            {
                state._angleUD.reset();
            }
            else
            {
                const U8 speed = std::abs( yRel ) > 1 ? 255u : 192u;
                state._angleUD.push( {speed, yRel > 0 ? MoveDirection::POSITIVE : MoveDirection::NEGATIVE} );
            }
        }

        return Attorney::SceneInput::mouseMoved( &_parentScene, argInOut);
    }

    bool SceneInput::onMouseButtonInternal( Input::MouseButtonEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        InputParams params(argInOut._deviceType,
                           argInOut._deviceIndex,
                           to_base(argInOut.button()));

        params._coords =
        {
            argInOut.state().X.abs,
            argInOut.state().Y.abs
        };

        return handleCallbacks( getMouseMapping( argInOut.button() ), params, argInOut.modMask(), argInOut.pressedState() == Input::InputState::PRESSED );
    }

    bool SceneInput::onJoystickButtonInternal(Input::JoystickEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        const Input::Joystick joy = argInOut._joystick;

        return handleCallbacks( getJoystickMapping( joy, argInOut._type, argInOut._elementIndex ),
                                InputParams( argInOut._deviceType, argInOut._deviceIndex, argInOut._elementIndex ),
                                Input::CurrentKeyModifierMask(),
                                argInOut._state == Input::InputState::PRESSED );
    }

    bool SceneInput::onJoystickAxisMovedInternal(Input::JoystickEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        const Input::Joystick joy = argInOut._joystick;

        InputParams params(argInOut._deviceType,
                           argInOut._deviceIndex,
                           argInOut._elementIndex);

        params._signedData[0] = argInOut._axisMovement[0]; // value
        params._signedData[1] = argInOut._axisMovement[1]; // deadzone

        return handleCallbacks( getJoystickMapping( joy, argInOut._type, argInOut._elementIndex ), params, Input::CurrentKeyModifierMask(), true );
    }

    bool SceneInput::onJoystickPovMovedInternal(Input::JoystickEvent& argInOut)
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        const Input::Joystick joy = argInOut._joystick;

        InputParams params(argInOut._deviceType,
                           argInOut._deviceIndex,
                           argInOut._elementIndex);
        params._povMask = argInOut._povMask;

        return handleCallbacks( getJoystickMapping( joy, argInOut._type, argInOut._elementIndex ), params, Input::CurrentKeyModifierMask(), true );
    }

    bool SceneInput::onJoystickBallMovedInternal( Input::JoystickEvent& argInOut )
    {
        if ( !drivesPlayer( argInOut ) )
        {
            return false;
        }

        const Input::Joystick joy = argInOut._joystick;

        InputParams params(argInOut._deviceType,
                           argInOut._deviceIndex,
                           argInOut._elementIndex);
        params._signedData[0] = argInOut._ballRelMovement[0]; //xRel
        params._signedData[1] = argInOut._ballRelMovement[1]; //yRel

        return handleCallbacks( getJoystickMapping( joy, argInOut._type, argInOut._elementIndex ), params, Input::CurrentKeyModifierMask(), true );
    }

    bool SceneInput::onJoystickRemapInternal( [[maybe_unused]] Input::JoystickEvent& argInOut )
    {
        return false;
    }

    bool SceneInput::onTextInputInternal( [[maybe_unused]] Input::TextInputEvent& argInOut )
    {
        return false;
    }

    bool SceneInput::onTextEditInternal( [[maybe_unused]] Input::TextEditEvent& argInOut )
    {
        return false;
    }

    bool SceneInput::onDeviceAddOrRemoveInternal(Input::InputEvent& argInOut)
    {
        // Keyboards and mice bind as one device per type, so unplugging one of several must not unbind them all.
        if ( argInOut._eventType != Input::InputEventType::DEVICE_REMOVED ||
             argInOut._deviceType == Input::InputDeviceType::KEYBOARD ||
             argInOut._deviceType == Input::InputDeviceType::MOUSE )
        {
            return false;
        }

        const bool wasBound = _deviceBindings.boundPlayer( argInOut._deviceType, argInOut._deviceIndex ) != Input::DeviceBindings::NO_PLAYER;
        unbindDevice( argInOut._deviceType, argInOut._deviceIndex );
        return wasBound;
    }

    bool SceneInput::drivesPlayer( const Input::InputEvent& event ) const noexcept
    {
        return _deviceBindings.playerForDevice( event._deviceType, event._deviceIndex ) != Input::DeviceBindings::NO_PLAYER;
    }

    bool SceneInput::bindDevice( const PlayerIndex player, const Input::InputDeviceType deviceType, const U32 deviceIndex )
    {
        const PlayerIndex previousMousePlayer = mousePlayer();
        const PlayerIndex previous = _deviceBindings.playerForDevice( deviceType, deviceIndex );
        if ( !_deviceBindings.bind( deviceType, deviceIndex, player ) )
        {
            return false;
        }

        endMouseGestures( previousMousePlayer );

        if ( previous != player )
        {
            releaseHeldMovement( previous );
        }
        return true;
    }

    void SceneInput::unbindDevice( const Input::InputDeviceType deviceType, const U32 deviceIndex )
    {
        const PlayerIndex previousMousePlayer = mousePlayer();
        const PlayerIndex previous = _deviceBindings.playerForDevice( deviceType, deviceIndex );
        _deviceBindings.unbindDevice( deviceType, deviceIndex );
        releaseHeldMovement( previous );
        endMouseGestures( previousMousePlayer );
    }

    PlayerIndex SceneInput::mousePlayer() const noexcept
    {
        return _deviceBindings.playerForDevice( Input::InputDeviceType::MOUSE, 0u );
    }

    void SceneInput::endMouseGestures( const PlayerIndex previousPlayer )
    {
        if ( previousPlayer != Input::DeviceBindings::NO_PLAYER && previousPlayer != mousePlayer() )
        {
            Attorney::SceneInput::endMouseGestures( &_parentScene, previousPlayer );
        }
    }

    void SceneInput::releaseHeldMovement() noexcept
    {
        for ( U8 player = 0u; player < Config::MAX_LOCAL_PLAYER_COUNT; ++player )
        {
            releaseHeldMovement( player );
        }
    }

    void SceneInput::releaseHeldMovement( const PlayerIndex player ) noexcept
    {
        if ( player < Config::MAX_LOCAL_PLAYER_COUNT )
        {
            _parentScene.state()->playerState( player ).resetMoveDirections();
        }
    }

    U32 SceneInput::bindFirstFreeGamepad( const PlayerIndex player )
    {
        const Input::GamepadSlots& gamepads = _parentScene.context().input().gamepads();
        for ( size_t slot = 0u; slot < Input::GamepadSlots::CAPACITY; ++slot )
        {
            const U32 device = gamepads.device( static_cast<Input::Joystick>(slot) );
            if ( device != Input::GamepadSlots::NO_DEVICE &&
                 _deviceBindings.boundPlayer( Input::InputDeviceType::GAMEPAD, device ) == Input::DeviceBindings::NO_PLAYER &&
                 bindDevice( player, Input::InputDeviceType::GAMEPAD, device ) )
            {
                return device;
            }
        }

        return Input::GamepadSlots::NO_DEVICE;
    }

    bool SceneInput::addKeyMapping( const Input::KeyCode key, const PressReleaseActions::Entry& keyCbks )
    {
        return _keyMap[key].add( keyCbks );
    }

    bool SceneInput::removeKeyMapping( const Input::KeyCode key )
    {
        const KeyMap::iterator it = _keyMap.find( key );
        if ( it != std::end( _keyMap ) )
        {
            _keyMap.erase( it );
            return false;
        }

        return false;
    }

    const PressReleaseActionCbks* SceneInput::getKeyMapping( const Input::KeyCode key )
    {
        if ( const PressReleaseActionCbks* cached = _bindingCache.findKey( key ); cached != nullptr )
        {
            return cached;
        }

        const KeyMap::const_iterator it = _keyMap.find( key );
        if ( it != std::cend( _keyMap ) )
        {
            return _bindingCache.resolveKey( key, it->second, _actionList );
        }

        return nullptr;
    }

    bool SceneInput::addMouseMapping( const Input::MouseButton button, const PressReleaseActions::Entry& btnCbks )
    {
        return _mouseMap[button].add( btnCbks );
    }

    bool SceneInput::removeMouseMapping( const Input::MouseButton button )
    {
        const MouseMap::iterator it = _mouseMap.find( button );
        if ( it != std::end( _mouseMap ) )
        {
            _mouseMap.erase( it );
            return false;
        }

        return false;
    }

    const PressReleaseActionCbks* SceneInput::getMouseMapping( const Input::MouseButton button )
    {
        if ( const PressReleaseActionCbks* cached = _bindingCache.findMouse( button ); cached != nullptr )
        {
            return cached;
        }

        const MouseMap::const_iterator it = _mouseMap.find( button );
        if ( it != std::cend( _mouseMap ) )
        {
            return _bindingCache.resolveMouse( button, it->second, _actionList );
        }

        return nullptr;
    }

    bool SceneInput::addJoystickMapping( const Input::Joystick device, const Input::JoystickElementType elementType, const U32 id, const PressReleaseActions::Entry& btnCbks )
    {
        const JoystickMapKey key{
            ._id = id,
            ._element = elementType
        };

        return _joystickMap[to_base( device )][key].add( btnCbks );
    }

    bool SceneInput::removeJoystickMapping( const Input::Joystick device, const Input::JoystickElementType elementType, const U32 id )
    {
        JoystickMapEntry& entry = _joystickMap[to_base( device )];

        const JoystickMapEntry::iterator it = entry.find(
            {
            ._id = id,
            ._element = elementType
            }
        );
        if ( it != std::end( entry ) )
        {
            entry.erase( it );
            return false;
        }

        return false;
    }

    const PressReleaseActionCbks* SceneInput::getJoystickMapping( const Input::Joystick device, const Input::JoystickElementType elementType, U32 id )
    {
        const JoystickMapKey key{ ._id = id, ._element = elementType };

        if ( const PressReleaseActionCbks* cached = _bindingCache.findJoystick( device, key ); cached != nullptr )
        {
            return cached;
        }

        const JoystickMap::const_iterator itDevice = _joystickMap.find( to_base( device ) );
        if ( itDevice == std::cend( _joystickMap ) )
        {
            return nullptr;
        }

        const JoystickMapEntry::const_iterator it = itDevice->second.find( key );
        if ( it != std::cend( itDevice->second ) )
        {
            return _bindingCache.resolveJoystick( device, key, it->second, _actionList );
        }

        return nullptr;
    }

    InputActionList& SceneInput::actionList() noexcept
    {
        return _actionList;
    }

    void SceneInput::flushCache()
    {
        _bindingCache.flush();
    }
} //namespace Divide
