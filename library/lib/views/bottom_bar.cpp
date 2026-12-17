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

#include <borealis/core/theme.hpp>
#include <borealis/views/bottom_bar.hpp>

namespace brls
{

// An outer box floating over the content, an inner wrapper holding the hints.
const std::string bottomBarXML = R"xml(

<brls:Box
    width="auto"
    height="auto"
    axis="row"
    justifyContent="flexEnd"
    alignItems="flexEnd">

    <brls:Box
        id="brls/bottombar/hint_wrap"
        width="auto"
        height="auto"
        axis="row"
        alignItems="center">

        <brls:Hints
            width="auto"
            height="auto"/>

    </brls:Box>

</brls:Box>
)xml";

BottomBar::BottomBar()
{
    this->inflateFromXMLString(bottomBarXML);

    // Float over the content, pinned to the bottom edge.
    this->setPositionType(PositionType::ABSOLUTE);
    this->setPositionBottom(0);
    this->setPositionRight(0);
    this->setPositionLeft(0);

    this->configureFooter();
}

void BottomBar::setContentInsetLeft(float inset)
{
    this->leftInset = inset;
    this->configureFooter();
}

void BottomBar::setContentStacked(bool stacked)
{
    if (this->stacked == stacked)
        return;
    this->stacked = stacked;
    this->configureFooter();
}

void BottomBar::configureFooter()
{
    Theme theme   = Application::getTheme();
    NVGcolor bg   = theme["brls/background"];
    NVGcolor fade = bg;
    fade.a        = 0.0f;

    // Start the bar after a left sidebar, unless a stacked view fills the width.
    this->setPositionLeft(this->stacked ? 0.f : this->leftInset);

    // Soft vertical fade (transparent -> background) keeps hints legible.
    this->setHeight(Application::getStyle()["brls/bottom_bar/height"]);
    this->setBackground(ViewBackground::VERTICAL_LINEAR);
    this->backgroundStartColor = fade;
    this->backgroundEndColor   = bg;
    this->setBackgroundCornerRadii(0, 0, 0, 0);

    // hints flush against the bottom-right corner, no badge chrome
    hintWrap->setPadding(0, 32.0f, 22.0f, 0);
}

View* BottomBar::hitTest(Point point)
{
    if (this->alpha == 0.0f || this->getVisibility() != Visibility::VISIBLE)
        return nullptr;

    // Never claim empty space: probe the hints so taps fall through.
    const auto& kids = this->getChildren();
    for (auto child = kids.rbegin(); child != kids.rend(); child++)
    {
        if (View* result = (*child)->hitTest(point))
            return result;
    }

    return nullptr;
}

View* BottomBar::create()
{
    return new BottomBar();
}

} // namespace brls
