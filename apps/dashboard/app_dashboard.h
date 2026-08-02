#ifndef APPS_DASHBOARD_H
#define APPS_DASHBOARD_H

#include "apps/iapp.h"

namespace apps {

class DashboardApp : public IApp {
public:
    void onEnter() override {}
    void onUpdate(float deltaTime) override {}
    void onExit() override {}
};

} // namespace apps

#endif // APPS_DASHBOARD_H
