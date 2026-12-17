/*
    Copyright 2021 XITRIX

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#include "borealis/views/widgets/battery.hpp"

#include "borealis/core/thread.hpp"

#define BATTERY_MAX_WIDTH 23.0f

namespace brls
{

BatteryWidget::BatteryWidget(float scale)
    : scale(scale)
{
    platform = Application::getPlatform();
    if (!platform->canShowBatteryLevel())
        return;

    setSize(Size(44 * scale, 44 * scale));

    level = new Rectangle();
    level->setDetachedPosition(11 * scale, 18 * scale);
    level->setSize(Size(BATTERY_MAX_WIDTH * scale, 10 * scale));
    level->detach();

    addView(level);
}

void BatteryWidget::updateState()
{
    static Time time = 0;
    Time now         = getCPUTimeUsec();
    if ((now - time) > 5000000)
    {
        brls::Logger::verbose("isBatteryCharging: {}; batteryLevel: {}", isBatteryCharging, batteryLevel);
#ifdef ANDROID
        isBatteryCharging = Application::getPlatform()->isBatteryCharging();
        batteryLevel      = Application::getPlatform()->getBatteryLevel() / 100.0f;
#else
        ASYNC_RETAIN
        brls::async([ASYNC_TOKEN]()
            {
                ASYNC_RELEASE
                isBatteryCharging = Application::getPlatform()->isBatteryCharging();
                batteryLevel      = Application::getPlatform()->getBatteryLevel() / 100.0f; });
#endif
        time = now;
    }
}

void BatteryWidget::draw(NVGcontext* vg, float x, float y, float width, float height, Style style, FrameContext* ctx)
{
    // The ctor early-returns leaving level null when unsupported: bail out before dereferencing it.
    if (!platform->canShowBatteryLevel())
        return;

    this->updateState();
    // Frame theme, already resolved and honouring themeOverride.
    NVGcolor color = ctx->theme["brls/bottom_bar/icon"];
    level->setColor(isBatteryCharging ? RGB(140, 251, 79) : a(color));
    level->setWidth(BATTERY_MAX_WIDTH * scale * batteryLevel);
    Box::draw(vg, x, y, width, height, style, ctx);

    // Outline (body and terminal) in the theme color, scaled from the 44x44 design size.
    const float s = width / 44.0f;
    nvgBeginPath(vg);
    nvgRect(vg, x + 7 * s, y + 13 * s, 33 * s, 19 * s);
    nvgRect(vg, x + 10 * s, y + 16 * s, 27 * s, 14 * s);
    nvgPathWinding(vg, NVG_HOLE);
    nvgRect(vg, x + 40 * s, y + 20 * s, 3 * s, 6 * s);
    nvgFillColor(vg, a(color));
    nvgFill(vg);
}

View* BatteryWidget::create()
{
    return new BatteryWidget();
}

} // namespace brls
