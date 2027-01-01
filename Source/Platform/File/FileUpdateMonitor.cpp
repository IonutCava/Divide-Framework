

#include "Headers/FileUpdateMonitor.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

UpdateListener::UpdateListener(FileUpdateCbk&& cbk)
    : _cbk(MOV(cbk))
{
}

void UpdateListener::addIgnoredExtension(const char* extension)
{
    _ignoredExtensions.emplace_back(extension);
}

void UpdateListener::addIgnoredEndCharacter(char character)
{
    _ignoredEndingCharacters.emplace_back(character);
}

void UpdateListener::handleFileAction([[maybe_unused]] const FW::WatchID watchid, const FW::String& dir, const FW::String& filename, const FW::Action action)
{
    // We can ignore files that end in a specific character. Many text editors, for example, append a '~' at the end of temp files
    if (!_ignoredEndingCharacters.empty() &&
        eastl::any_of(cbegin(_ignoredEndingCharacters),
                      cend(_ignoredEndingCharacters),
                      [filename](const char character) noexcept {
                          return std::tolower(static_cast<U8>(filename.back())) == std::tolower(static_cast<U8>(character));
                      }))
    {
        return;
    }

    // We can specify a list of extensions to ignore for a specific listener to avoid, for example, parsing temporary OS files
    if (!_ignoredExtensions.empty() && 
        eastl::any_of(cbegin(_ignoredExtensions),
                      cend(_ignoredExtensions),
                      [filename](const Str<8>& extension)
                      {
                          return hasExtension(filename, extension);
                      }))
    {
        return;
    }

    if (_cbk)
    {
        FileUpdateEvent evt = FileUpdateEvent::COUNT;
        switch (action)
        {
            case FW::Actions::Add:      evt = FileUpdateEvent::ADDED;    break;
            case FW::Actions::Delete:   evt = FileUpdateEvent::DELETED;  break;
            case FW::Actions::Modified: evt = FileUpdateEvent::MODIFIED; break;
            default:                    DIVIDE_UNEXPECTED_CALL();
        }

        _cbk(dir.c_str(), filename.c_str(), evt);
    }
}

void UpdateListener::handleMissedChanges([[maybe_unused]] const FW::WatchID watchid, const FW::String& dir)
{
    Console::warnfn( LOCALE_STR( "WARN_FILE_WATCHER_TOO_MANY_CHANGES" ), dir );
}

}; //namespace Divide;
