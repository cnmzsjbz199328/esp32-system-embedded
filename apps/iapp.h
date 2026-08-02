#ifndef APPS_IAPP_H
#define APPS_IAPP_H

namespace apps {

class IApp {
public:
    virtual ~IApp() = default;
    virtual void onEnter() = 0;
    virtual void onUpdate(float deltaTime) = 0;
    virtual void onExit() = 0;
};

} // namespace apps

#endif // APPS_IAPP_H
