#ifndef APPS_REMINDER_H
#define APPS_REMINDER_H

#include "apps/iapp.h"

namespace apps {

class ReminderApp : public IApp {
public:
    void onEnter() override {}
    void onUpdate(float deltaTime) override {}
    void onExit() override {}
};

} // namespace apps

#endif // APPS_REMINDER_H
