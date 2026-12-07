

#include "Headers/SceneGUIElements.h"

#include "Headers/GUI.h"
#include "Headers/GUIFlash.h"
#include "Headers/GUIText.h"

#include "Platform/Video/Headers/GFXDevice.h"

namespace Divide {

SceneGUIElements::SceneGUIElements(Scene& parentScene, GUI& context)
    : GUIInterface(context),
      SceneComponent(parentScene)
{
}

const TextElementBatch& SceneGUIElements::updateAndGetText() {
    const GUIMap& map = _guiElements[to_base(GUIType::GUI_TEXT)];
    _textBatch.data().resize(map.size());

    U32 idx = 0;
    for (const GUIMap::value_type& guiStackIterator : map) {
        GUIText& textElement = static_cast<GUIText&>(*guiStackIterator.second.first);
        if (textElement.visible() && !textElement.text().empty()) {
            // Assign into the slot kept from the previous frame. operator= copy-constructs
            // each line at its current size, so a later longer value allocates again.
            _textBatch.data()[idx].assignRetaining(textElement);
            ++idx;
        }
    }

    _textBatch.data().resize(idx);
    return _textBatch;
}

void SceneGUIElements::onEnable() {
    for (U8 i = 0; i < to_base(GUIType::COUNT); ++i) {
        for (const GUIMap::value_type& guiStackIterator : _guiElements[i]) {
            guiStackIterator.second.first->visible(guiStackIterator.second.second);
        }
    }
}

void SceneGUIElements::onDisable() {
    for (U8 i = 0; i < to_base(GUIType::COUNT); ++i) {
        for (const GUIMap::value_type& guiStackIterator : _guiElements[i]) {
            guiStackIterator.second.first->visible(false);
        }
    }
}

} // namespace Divide
