#ifndef APPS_VOICE_ASSISTANT_H
#define APPS_VOICE_ASSISTANT_H

#include "apps/iapp.h"

namespace apps {

class VoiceAssistantApp : public IApp {
public:
    void onEnter() override {}
    void onUpdate(float deltaTime) override {}
    void onExit() override {}
};

} // namespace apps

#endif // APPS_VOICE_ASSISTANT_H
