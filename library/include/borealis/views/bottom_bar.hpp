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

#pragma once

#include <borealis/core/application.hpp>
#include <borealis/core/bind.hpp>
#include <borealis/core/box.hpp>

namespace brls
{

// The bottom bar floats the controller button hints bottom-right on a soft fade.
class BottomBar : public Box
{
  public:
    BottomBar();
    static View* create();

    // Only the hints (children) may grab touch; the empty area falls through.
    View* hitTest(Point point) override;

    // px from the window left edge where the gradient starts (sidebar width).
    void setContentInsetLeft(float inset);

    // When a view is stacked on top (full-width), the scrim spans edge to edge.
    void setContentStacked(bool stacked);

  private:
    // (Re)applies the floating gradient layout.
    void configureFooter();

    BRLS_BIND(Box, hintWrap, "brls/bottombar/hint_wrap");
    float leftInset = 0.f;
    bool stacked    = false;
};

} // namespace brls
