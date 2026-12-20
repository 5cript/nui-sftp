#include <backend/pty/windows/conpty.hpp>
#include <backend/pty/windows/pipe.hpp>
#include <nui/utility/scope_exit.hpp>
#include <utility/output_credit.hpp>

#include <windows.h>
#include <WinCon.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <atomic>
#include <utility>

namespace bp2 = boost::process::v2;

using HPCON = void*;

using CreatePseudoConsoleFn =
    HRESULT(__stdcall*)(COORD size, HANDLE hInput, HANDLE hOutput, DWORD dwFlags, HPCON* phPC);
using ResizePseudoConsoleFn = HRESULT(__stdcall*)(HPCON hPC, COORD size);
using ClosePseudoConsoleFn = HRESULT(__stdcall*)(HPCON hPC);

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
constexpr static int ProcThreadAttributePseudoConsole = 22;
#    define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE \
        ProcThreadAttributeValue(ProcThreadAttributePseudoConsole, FALSE, TRUE, FALSE)
#endif

namespace ConPTY
{
    struct PseudoConsole::Implementation
    {
        HPCON consoleHandle;
        Pipe inputPipe;
        Pipe outputPipe;
        HMODULE kernel32;
        CreatePseudoConsoleFn createPseudoConsole;
        ResizePseudoConsoleFn resizePseudoConsole;
        ClosePseudoConsoleFn closePseudoConsole;

        std::thread readerThread;
        bool isReading;
        std::atomic_bool shallStopReading;
        /** @brief Set before the reader thread starts, unchanged while it runs. */
        std::optional<Utility::OutputCredit> outputCredit;
        /** @brief The programs of a closing console end once all output is read, the reader ignores the limit. */
        std::atomic_bool isClosing;
        /** @brief Held by the waiting reader and taken before a wake, so no wake is lost. */
        std::mutex readerWakeGuard;
        std::condition_variable readerWake;
        std::mutex readingEndGuard;
        /** @brief The reader passed on its last output or stopped, guarded by readingEndGuard. */
        bool readingEnded;
        /** @brief Called by the reader once it ended, guarded by readingEndGuard. */
        std::function<void()> onReadingFinished;

        Implementation()
            : consoleHandle{nullptr}
            , inputPipe{}
            , outputPipe{}
            , kernel32{LoadLibrary("kernel32.dll")}
#pragma clang diagnostic push
// This is winapi for you.
#pragma clang diagnostic ignored "-Wcast-function-type-strict"
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
            , createPseudoConsole{reinterpret_cast<CreatePseudoConsoleFn>(
                  GetProcAddress(kernel32, "CreatePseudoConsole"))}
            , resizePseudoConsole{reinterpret_cast<ResizePseudoConsoleFn>(
                  GetProcAddress(kernel32, "ResizePseudoConsole"))}
            , closePseudoConsole{reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(kernel32, "ClosePseudoConsole"))}
#pragma clang diagnostic pop
            , readerThread{}
            , isReading{false}
            , shallStopReading{false}
            , outputCredit{}
            , isClosing{false}
            , readerWakeGuard{}
            , readerWake{}
            , readingEndGuard{}
            , readingEnded{false}
            , onReadingFinished{}
        {}
        ~Implementation()
        {
            FreeLibrary(kernel32);
        }
        /**
         * @brief Whether the reader may pass on more output: the limit is not reached, or the console closes.
         */
        bool mayRead() const noexcept
        {
            return isClosing || !outputCredit || outputCredit->available() > 0u;
        }

        /**
         * @brief Wakes the reader waiting for mayRead() or the stop, after the change it waits for was made.
         */
        void wakeReader()
        {
            {
                std::scoped_lock lock{readerWakeGuard};
            }
            readerWake.notify_all();
        }

        Implementation(const Implementation&) = delete;
        Implementation& operator=(const Implementation&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation&&) = delete;
    };

    PseudoConsole::PseudoConsole()
        : impl_(std::make_unique<Implementation>())
    {}
    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL_NO_DTOR(PseudoConsole);

    PseudoConsole::~PseudoConsole()
    {
        if (!moveDetector_.wasMoved())
        {
            close();
            if (impl_->isReading)
                stopReading();
        }
    }

    void PseudoConsole::close()
    {
        if (impl_->consoleHandle == nullptr)
            return;
        impl_->isClosing = true;
        impl_->wakeReader();
        impl_->closePseudoConsole(impl_->consoleHandle);
        impl_->consoleHandle = nullptr;
    }

    bool PseudoConsole::closeAndFinishReading(std::function<void()> onFinished)
    {
        {
            std::scoped_lock lock{impl_->readingEndGuard};
            if (!impl_->isReading || impl_->readingEnded)
                return false;
            impl_->onReadingFinished = std::move(onFinished);
        }
        // The console ends once its programs are gone, then the pipe ends after its last output.
        close();
        return true;
    }

    void PseudoConsole::closeOtherPipeEnd()
    {
        impl_->inputPipe.closeReadSide();
        impl_->outputPipe.closeWriteSide();
    }

    bool PseudoConsole::initialize()
    {
        HRESULT result{S_OK};
        impl_->inputPipe.applyReadWrite<HANDLE>([this, &result](HANDLE inputRead, HANDLE) {
            impl_->outputPipe.applyReadWrite<HANDLE>([this, &result, inputRead](HANDLE, HANDLE outputWrite) {
                // TODO: do not hardcode the size
                result = impl_->createPseudoConsole({80, 30}, inputRead, outputWrite, 0, &impl_->consoleHandle);
            });
        });
        return FAILED(result) ? false : true;
    }

    void PseudoConsole::stopReading()
    {
        impl_->isReading = false;
        impl_->shallStopReading = true;
        impl_->wakeReader();
        if (impl_->readerThread.joinable())
            impl_->readerThread.join();
        impl_->outputPipe.closeReadSide();
    }

    void PseudoConsole::startReading(
        std::function<void(std::string_view)> onStdout,
        std::function<void(std::string_view)> onStderr,
        std::optional<std::size_t> unacknowledgedLimit
    )
    {
        impl_->isReading = true;
        impl_->shallStopReading = false;
        {
            std::scoped_lock lock{impl_->readingEndGuard};
            impl_->readingEnded = false;
        }
        if (unacknowledgedLimit)
            impl_->outputCredit.emplace(*unacknowledgedLimit);
        impl_->readerThread = std::thread{[this, onStdout = std::move(onStdout), onStderr = std::move(onStderr)]() {
            std::vector<char> buffer(4096);
            bool pipeEnded = false;
            while (!impl_->shallStopReading && !pipeEnded)
            {
                // Output waiting for an acknowledgement stays in the pipe.
                if (!impl_->mayRead())
                {
                    std::unique_lock lock{impl_->readerWakeGuard};
                    impl_->readerWake.wait(
                        lock,
                        [this]()
                        {
                            return impl_->mayRead() || impl_->shallStopReading;
                        }
                    );
                    continue;
                }
                std::size_t bytesRead{0};
                pipeEnded = !impl_->outputPipe.read(buffer, bytesRead);
                if (bytesRead == 0)
                {
                    if (pipeEnded)
                        continue;
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                if (impl_->outputCredit)
                    impl_->outputCredit->spend(bytesRead);
                if (onStdout)
                    onStdout(std::string_view{buffer.data(), bytesRead});
            }
            std::function<void()> onFinished{};
            {
                std::scoped_lock lock{impl_->readingEndGuard};
                impl_->readingEnded = true;
                onFinished = std::exchange(impl_->onReadingFinished, {});
            }
            if (onFinished)
                onFinished();
        }};
    }

    void PseudoConsole::acknowledgeOutput(std::size_t bytes)
    {
        if (!impl_->outputCredit)
            return;
        impl_->outputCredit->acknowledge(bytes);
        impl_->wakeReader();
    }

    bool PseudoConsole::write(std::string_view data)
    {
        return impl_->inputPipe.write(data);
    }

    bool PseudoConsole::prepareProcessLauncher(boost::process::v2::windows::default_launcher& launcher)
    {
        auto& si = launcher.startup_info;

        size_t bytesRequired;
        InitializeProcThreadAttributeList(NULL, 1, 0, &bytesRequired);

        si.lpAttributeList =
            reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, bytesRequired));
        if (!si.lpAttributeList)
            return false;

        Nui::ScopeExit cleanupLpAttributeList{[&si]() noexcept {
            HeapFree(GetProcessHeap(), 0, si.lpAttributeList);
        }};

        si.StartupInfo.hStdInput = 0;
        si.StartupInfo.hStdOutput = 0;
        si.StartupInfo.hStdError = 0;
        si.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;

        if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytesRequired))
            return false;

        if (!UpdateProcThreadAttribute(
                si.lpAttributeList,
                0,
                PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                impl_->consoleHandle,
                sizeof(HPCON),
                nullptr,
                nullptr))
        {
            return false;
        }

        cleanupLpAttributeList.disarm();
        return true;
    }

    void PseudoConsole::resize(short width, short height)
    {
        width = std::max(static_cast<short>(1), width);
        height = std::max(static_cast<short>(1), height);

        impl_->resizePseudoConsole(impl_->consoleHandle, {width, height});
    }

    PseudoConsole createPseudoConsole()
    {
        auto pseudoConsole{PseudoConsole{}};
        pseudoConsole.initialize();
        return pseudoConsole;
    }
}