#include <frontend/page_frame.hpp>
#include <frontend/scroll_memory.hpp>

#include <nui/core.hpp>
#include <nui/frontend/bindings.hpp>
#include <nui/frontend/dom/dom.hpp>
#include <nui/frontend/val.hpp>

#include <memory>

namespace
{
    std::unique_ptr<NuiSftpPage::PageFrame> pageFrame;
    std::unique_ptr<Nui::Dom::Dom> dom;
    std::unique_ptr<NuiSftpPage::ScrollMemory> scrollMemory;
}

extern "C" void frontendMain()
{
    pageFrame = std::make_unique<NuiSftpPage::PageFrame>();
    dom = std::make_unique<Nui::Dom::Dom>();
    dom->setBody(pageFrame->render());
    pageFrame->start();
    scrollMemory = std::make_unique<NuiSftpPage::ScrollMemory>();
    scrollMemory->start();
}

EMSCRIPTEN_BINDINGS(nui_sftp_webpage)
{
    emscripten::function("main", &frontendMain);
}
