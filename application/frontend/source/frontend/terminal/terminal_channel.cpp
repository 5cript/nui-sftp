#include <frontend/terminal/terminal_channel.hpp>
#include <frontend/terminal/channel_interface.hpp>
#include <utility/echo_suppressor.hpp>
#include <utility/shell_integration.hpp>
#include <utility/typed_line_buffer.hpp>
#include <log/log.hpp>
#include <frontend/nlohmann_compat.hpp>

#include <nui/frontend/api/console.hpp>
#include <nui/frontend/api/json.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cctype>
#include <deque>
#include <string_view>
#include <utility>
#include <vector>

// clang-format off
#ifdef NUI_INLINE
// @inline(js, xterm-js)
js_import { Terminal } from "@xterm/xterm";
js_import { FitAddon } from "@xterm/addon-fit";
js_import { SerializeAddon } from "@xterm/addon-serialize";
js_import { WebglAddon } from "@xterm/addon-webgl";
js_import { nanoid } from "nanoid";

globalThis.terminalUtility = {};
globalThis.terminalUtility.stringToUint8Array = (str) => {
    return new TextEncoder().encode(str);
};
globalThis.terminalUtility.terminals = new Map();
// The WebGL addon activates on open and throws there without WebGL2, so it is loaded after opening.
// Without it, or once its context is lost, xterm renders with the DOM renderer.
const loadWebglRenderer = (terminal, addons) => {
    const webgl = new WebglAddon();
    try {
        terminal.loadAddon(webgl);
    } catch (error) {
        webgl.dispose();
        return;
    }
    webgl.onContextLoss(() => {
        webgl.dispose();
        addons.rendererAddon = undefined;
    });
    addons.rendererAddon = webgl;
};

globalThis.terminalUtility.createTerminal = (host, options, takesFocus) => {
    const defaultedOptions = {
        cursorBlink: true,
        fontSize: 14,
        fontFamily: "courier-new, courier, monospace",
        theme: {
            background: "#000000",
            foreground: "#FFFFFF",
        },
        ...options,
        cols: 80,
        rows: 30
    };

    const terminal = new Terminal(defaultedOptions);
    const addons = {
        fitAddon: new FitAddon(),
        rendererAddon: undefined,
        serializeAddon: new SerializeAddon()
    };
    for (const [key, value] of Object.entries(addons))
    {
        if (value)
            terminal.loadAddon(value);
    }

    const id = nanoid();

    // Resizing:
    // Lumino collapses inactive dock tabs to near-zero dimensions, which would
    // otherwise drive a refit that sends cols=0/rows=0 to the pty and clobbers
    // the user's stty settings. Guard by contentRect and offsetParent so only
    // genuine size changes propagate.
    const resizeObserver = new ResizeObserver((entries) => {
        globalThis.requestAnimationFrame(() => {
            if (!Array.isArray(entries) || !entries.length)
                return;

            const rect = entries[0].contentRect;
            if (rect.width <= 0 || rect.height <= 0)
                return;
            if (host.offsetParent === null)
                return;

            open();
            globalThis.terminalUtility.refitTerminal(id);
        });
    });
    addons.resizeObserver = resizeObserver;
    globalThis.terminalUtility.set(id, terminal, addons);

    // A hidden terminal opens once it is shown: without a layout xterm measures the width of each cell anew whenever it
    // renders, which blocks the page for seconds.
    const opening = { host, isOpen: false, takesFocus, open: () => open() };
    const open = () => {
        if (opening.isOpen || !globalThis.terminalUtility.terminals.has(id))
            return;
        opening.isOpen = true;
        terminal.open(host);
        if (options.renderer === "webgl")
            loadWebglRenderer(terminal, addons);
        if (opening.takesFocus)
            terminal.focus();
    };
    globalThis.terminalUtility.get(id).opening = opening;

    const observeOnceConnected = () => {
        if (!globalThis.terminalUtility.terminals.has(id))
            return;
        if (!host.isConnected) {
            requestAnimationFrame(observeOnceConnected);
            return;
        }
        resizeObserver.observe(host);
        if (host.offsetParent !== null)
            open();
        else
            opening.takesFocus = false;
    };
    observeOnceConnected();
    return id;
};
// Focuses the terminal, one that is not open yet once it opens.
globalThis.terminalUtility.focusTerminal = (id) => {
    const { terminal, opening } = globalThis.terminalUtility.get(id);
    if (opening.isOpen)
        terminal.focus();
    else
        opening.takesFocus = true;
};
// xterm pastes only into an open terminal.
globalThis.terminalUtility.pasteIntoTerminal = (id, text) => {
    const { terminal, opening } = globalThis.terminalUtility.get(id);
    opening.open();
    terminal.paste(text);
};
globalThis.terminalUtility.getTerminal = (id) => {
    if (!globalThis.terminalUtility.terminals.has(id))
        return undefined;
    const obtained = globalThis.terminalUtility.terminals.get(id);
    if (!obtained.hasOwnProperty("terminal"))
        return undefined;
    return obtained.terminal;
};
globalThis.terminalUtility.refitTerminal = (id) => {
    if (!globalThis.terminalUtility.terminals.has(id))
        return;

    const terminalStuff = globalThis.terminalUtility.get(id);
    terminalStuff.addons.fitAddon.fit();
};
globalThis.terminalUtility.disposeTerminal = (id) => {
    if (!globalThis.terminalUtility.terminals.has(id))
        return;

    const terminalStuff = globalThis.terminalUtility.get(id);
    terminalStuff.addons.resizeObserver.disconnect();
    terminalStuff.terminal.dispose();
    globalThis.terminalUtility.terminals.delete(id);
};
globalThis.terminalUtility.set = (id, terminal, addons) => {
    globalThis.terminalUtility.terminals.set(id, {
        terminal: terminal,
        addons: addons
    });
};
// The texts each terminal took and did not process yet, in order.
const unprocessedTexts = new WeakMap();
globalThis.terminalUtility.dumpTerminal = (id) => {
    const found = globalThis.terminalUtility.get(id);
    if (!found)
        return undefined;
    return found.addons.serializeAddon.serialize() + (unprocessedTexts.get(found.terminal) ?? []).join("");
};
// xterm throws once more output waits than it keeps. Caught here: an exception that unwinds through the WebAssembly
// code calling write runs no destructors there, thousands of them corrupted the memory of the frontend.
// onWritten runs once the terminal processed the text, not when it refused it.
// Returns the message of what was thrown, nothing when the terminal took the text.
globalThis.terminalUtility.write = (terminal, text, onWritten) => {
    if (!unprocessedTexts.has(terminal))
        unprocessedTexts.set(terminal, []);
    const waiting = unprocessedTexts.get(terminal);
    waiting.push(text);
    try {
        terminal.write(text, () => {
            waiting.shift();
            onWritten?.();
        });
        return undefined;
    } catch (error) {
        waiting.pop();
        return String(error?.message ?? error);
    }
};
globalThis.terminalUtility.replayIntoTerminal = (id, text) => {
    const found = globalThis.terminalUtility.get(id);
    if (!found)
        return undefined;
    return globalThis.terminalUtility.write(found.terminal, text);
};
globalThis.terminalUtility.get = (id) => {
    if (!globalThis.terminalUtility.terminals.has(id))
        return undefined;
    return globalThis.terminalUtility.terminals.get(id);
};
// Shell integration: xterm's own parser is a correct, chunk safe OSC parser, so the sequences the
// preexec hooks emit are picked up here instead of scanning the byte stream ourselves. Returning
// true swallows the sequence so it never reaches the screen.
globalThis.terminalUtility.registerOscHandler = (id, code, cb) => {
    const terminal = globalThis.terminalUtility.getTerminal(id);
    if (!terminal)
        return undefined;
    return terminal.parser.registerOscHandler(code, (payload) => {
        cb(payload);
        return true;
    });
};
// Calls back when the terminal gains focus or its dock tab is clicked (terminal-tab-activated,
// dispatched on the channel element by the Lumino widget). The returned disposable detaches the
// listeners.
globalThis.terminalUtility.registerInteractionListener = (id, cb) => {
    const host = globalThis.terminalUtility.get(id)?.opening.host;
    const channelElement = host?.closest(".terminal-channel");
    const onFocus = (event) => {
        if (event.target.classList.contains("xterm-helper-textarea"))
            cb(event);
    };
    host?.addEventListener("focusin", onFocus);
    channelElement?.addEventListener("terminal-tab-activated", cb);
    return {
        dispose: () => {
            host?.removeEventListener("focusin", onFocus);
            channelElement?.removeEventListener("terminal-tab-activated", cb);
        }
    };
};
// @endinline

// @inline(css, xterm-js-css)
@import "../../node_modules/@xterm/xterm/css/xterm.css";
// @endinline
#endif
// clang-format on

namespace
{
    /**
     * @brief How long the output has to be quiet before the echo filter lets go of what it holds.
     */
    constexpr int echoReleaseDelayMilliseconds = 100;

    /**
     * @brief What xterm throws when it drops output because more waits than it keeps.
     */
    constexpr std::string_view outputDiscardedMessage = "write data discarded";

    Nui::val terminalUtility()
    {
        return Nui::val::global("terminalUtility");
    }
    void debugPrintTerminalWrite(std::string const& data, bool isUserInput)
    {
        if (Log::level() > Log::Level::Debug)
            return;

        std::string debugPrint;
        for (auto c : data)
        {
            if (c == '\r')
            {
                debugPrint += "\\r";
            }
            else if (c == '\n')
            {
                debugPrint += "\\n";
            }
            else if (std::isprint(static_cast<unsigned char>(c)))
            {
                debugPrint += c;
            }
            else
            {
                debugPrint += "\\x" + std::to_string(static_cast<int>(c));
            }
        }
        if (isUserInput)
        {
            // Never Log Here! Could contain sensitive data!
        }
        else
        {
            // Log::debug("Terminal::received", debugPrint);
        }
    }
}

struct TerminalChannel::Implementation
{
    Ids::ChannelId channelId{};
    std::string termId{};
    std::string command{};
    /**
     * @brief What arrived before the terminal opened.
     */
    struct CachedWrite
    {
        std::string data;
        bool isUserInput;
        Utility::OutputReceipt receipt;
    };
    std::vector<CachedWrite> writeCache{};
    /** @brief The terminal dropped output once already, which the log tells only once. */
    bool outputDropReported{false};
    /** @brief A write to the terminal failed otherwise once already, which the log tells only once. */
    bool writeFailureReported{false};
    /**
     * @brief One receipt per write the terminal took, completed in order as it reports them processed. Writes without
     *        a receipt hold an empty one.
     */
    std::deque<Utility::OutputReceipt> unprocessedWrites{};
    /** @brief Completes the oldest of unprocessedWrites, made by the first write. */
    Nui::val onWritten{Nui::val::undefined()};
    std::function<void(std::string const&, bool, Utility::OutputReceipt)> doWrite{};
    Persistence::HistoryCaptureMode captureMode{Persistence::HistoryCaptureMode::off};
    std::function<void(std::string const&)> onCommandExecuted{};
    /// Fired on every keystroke, on focus and on a click on its tab; marks this channel as the
    /// last-interacted one.
    std::function<void()> onInteracted{};
    /// Hides the echo of the shell integration bootstrap from the user.
    Utility::EchoSuppressor echoSuppressor{};
    /// Releases what the echo filter holds once the output went quiet; undefined while none is set.
    Nui::val echoReleaseTimer{Nui::val::undefined()};
    /// Simple mode only: the line the user is typing, assembled from their own keystrokes.
    Utility::TypedLineBuffer typedLineBuffer{[this](std::string const& line) {
        if (onCommandExecuted)
            onCommandExecuted(line);
    }};
    // Lifetime sentinel: xterm onData/onResize callbacks capture a weak_ptr to this.
    // When the TerminalChannel is destroyed (e.g. by closeChannel after connection loss),
    // the shared_ptr is released and weak_ptr::lock() returns nullptr, so stale callbacks
    // become no-ops instead of dereferencing the freed object.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    // xterm's onData/onResize return an IDisposable. Holding those explicitly
    // and calling dispose() on teardown deregisters our Nui::bind functors
    // from xterm's event emitter — otherwise the emitter can keep the C++
    // std::function alive past the session's lifetime, and any late-fire
    // (e.g. a queued resize during widget detach) reaches a freed `this`.
    Nui::val onDataDisposable{Nui::val::undefined()};
    Nui::val onResizeDisposable{Nui::val::undefined()};
    /// Same story for the OSC 633 handler of the smart capture mode.
    Nui::val oscHandlerDisposable{Nui::val::undefined()};
    /// Same story for the focus and tab listener that feeds onInteracted.
    Nui::val onInteractionDisposable{Nui::val::undefined()};
    TerminalEngine* engine;

    Nui::val terminal() const
    {
        return terminalUtility().call<Nui::val>("getTerminal", termId);
    }

    ChannelInterface* channel()
    {
        return engine->channel(channelId);
    }

    void writeUser(std::string const& data)
    {
        if (auto* chan = channel(); chan)
        {
            chan->write(data);
        }
    }

    void writeRespectingCache(std::string const& data, bool isUserInput, Utility::OutputReceipt receipt);
    /**
     * @brief Logs the first output the terminal dropped and the first other failure of a write. @p refusal is what
     *        terminalUtility.write returned.
     */
    void reportRefusedWrite(Nui::val const& refusal);
    void writeAfterCache(std::string const& data, bool isUserInput, Utility::OutputReceipt receipt);
    /**
     * @brief Writes @p output into the terminal, @p receipt is completed once the terminal processed it, or right
     *        away when it is not written.
     */
    void writeToTerminal(std::string const& output, Utility::OutputReceipt receipt = {});
    Nui::val writtenCallback();

    void cancelEchoRelease()
    {
        if (echoReleaseTimer.isUndefined())
            return;
        Nui::val::global("clearTimeout")(echoReleaseTimer);
        echoReleaseTimer = Nui::val::undefined();
    }

    /// The echo arrives in one burst, so bytes the filter still holds when the output goes quiet
    /// are real output, typically the space ending the prompt (the bootstrap starts with a space).
    void scheduleEchoRelease()
    {
        cancelEchoRelease();
        echoReleaseTimer = Nui::val::global("setTimeout")(
            Nui::bind([this, aliveWeak = std::weak_ptr<bool>(alive)]() {
                if (!aliveWeak.lock())
                    return;
                echoReleaseTimer = Nui::val::undefined();
                writeToTerminal(echoSuppressor.release());
            }),
            Nui::val{echoReleaseDelayMilliseconds}
        );
    }

    Implementation(
        TerminalEngine* engine,
        Ids::ChannelId channelId,
        Persistence::HistoryCaptureMode captureMode
    )
        : channelId{std::move(channelId)}
        , captureMode{captureMode}
        , engine{engine}
    {
        doWrite = [this](std::string const& data, bool isUserInput, Utility::OutputReceipt receipt)
        {
            writeRespectingCache(data, isUserInput, std::move(receipt));
        };
    }
};

void TerminalChannel::Implementation::writeRespectingCache(
    std::string const& data,
    bool isUserInput,
    Utility::OutputReceipt receipt
)
{
    if (termId.empty())
    {
        if (!data.empty())
            writeCache.push_back(CachedWrite{data, isUserInput, std::move(receipt)});
        return;
    }

    // Switch writing mode to cacheless:
    doWrite = [this](std::string const& cacheData, bool cacheIsUserInput, Utility::OutputReceipt cacheReceipt)
    {
        writeAfterCache(cacheData, cacheIsUserInput, std::move(cacheReceipt));
    };

    // Write out cache...
    auto cached = std::exchange(writeCache, {});
    for (auto& write : cached)
        doWrite(write.data, write.isUserInput, std::move(write.receipt));

    // Now write the new data:
    doWrite(data, isUserInput, std::move(receipt));
}

void TerminalChannel::Implementation::writeAfterCache(
    std::string const& data,
    bool isUserInput,
    Utility::OutputReceipt receipt
)
{
    if (data.empty())
        return;

    if (isUserInput)
    {
        writeUser(data);
    }
    else
    {
        cancelEchoRelease();
        writeToTerminal(echoSuppressor.filter(data), std::move(receipt));
        if (echoSuppressor.holding())
            scheduleEchoRelease();
    }
}

Nui::val TerminalChannel::Implementation::writtenCallback()
{
    if (onWritten.isUndefined())
    {
        onWritten = Nui::bind(
            [this, aliveWeak = std::weak_ptr<bool>(alive)]()
            {
                if (!aliveWeak.lock() || unprocessedWrites.empty())
                    return;
                unprocessedWrites.pop_front();
            }
        );
    }
    return onWritten;
}

void TerminalChannel::Implementation::writeToTerminal(std::string const& output, Utility::OutputReceipt receipt)
{
    if (output.empty())
        return;

    std::string nlFixedData;
    bool previousWasCR = false;
    for (auto c : output)
    {
        if (c == '\n')
        {
            if (!previousWasCR)
            {
                nlFixedData += '\r';
            }
            previousWasCR = false;
        }
        else if (c == '\r')
        {
            previousWasCR = true;
        }
        nlFixedData += c;
    }
    debugPrintTerminalWrite(nlFixedData, false);
    auto term = terminal();
    if (term.isUndefined())
    {
        Log::error("Failed to get terminal with id to write to it: '{}", termId);
        return;
    }
    const auto refusal = terminalUtility().call<Nui::val>("write", term, nlFixedData, writtenCallback());
    if (!refusal.isUndefined())
    {
        reportRefusedWrite(refusal);
        return;
    }
    unprocessedWrites.push_back(std::move(receipt));
}

void TerminalChannel::Implementation::reportRefusedWrite(Nui::val const& refusal)
{
    if (refusal.isUndefined())
        return;
    const auto message = refusal.as<std::string>();
    if (message.contains(outputDiscardedMessage))
    {
        if (!std::exchange(outputDropReported, true))
            Log::warn("Terminal '{}' dropped output it could not keep up with: {}", termId, message);
        return;
    }
    if (!std::exchange(writeFailureReported, true))
        Log::error("Writing to terminal '{}' failed: {}", termId, message);
}

TerminalChannel::TerminalChannel(
    TerminalEngine* engine,
    Ids::ChannelId channelId,
    Persistence::HistoryCaptureMode captureMode
)
    : impl_{std::make_unique<Implementation>(engine, std::move(channelId), captureMode)}
{}
TerminalChannel::~TerminalChannel() = default;
ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL_NO_DTOR(TerminalChannel);

std::string TerminalChannel::getAllTextContent() const
{
    const auto result = terminalUtility().call<Nui::val>("dumpTerminal", impl_->termId);
    if (!result.isString())
    {
        Log::error("Failed to dump terminal content for id: '{}'", impl_->termId);
        return "";
    }
    return result.as<std::string>();
}

void TerminalChannel::replayContent(std::string const& serializedDump)
{
    if (impl_->termId.empty())
    {
        Log::error("Cannot replay terminal content: no terminal id");
        return;
    }
    if (serializedDump.empty())
        return;
    impl_->reportRefusedWrite(terminalUtility().call<Nui::val>("replayIntoTerminal", impl_->termId, serializedDump));
}

std::string TerminalChannel::stealTerminal()
{
    const auto id = impl_->termId;
    impl_->termId.clear();
    return id;
}

void TerminalChannel::open(
    Nui::val host,
    Persistence::TerminalOptions const& options,
    bool takesFocus,
    std::function<void(bool, std::string const&)> onOpen
)
{
    if (isOpen())
        return;

    Log::info("Opening terminal channel");

    impl_->termId = terminalUtility().call<std::string>("createTerminal", host, asVal(options), takesFocus);

    auto term = impl_->terminal();
    if (term.isUndefined())
    {
        Log::error("Failed to get terminal with id: '{}", impl_->termId);
        dispose(
            [onOpen = std::move(onOpen)]()
            {
                onOpen(false, "Failed to get terminal");
            }
        );
        return;
    }

    Log::info("Channel terminal opened with id: '{}'", impl_->termId);

    impl_->onDataDisposable = term.call<Nui::val>(
        "onData",
        Nui::bind(
            [this, aliveWeak = std::weak_ptr<bool>(impl_->alive)](Nui::val data)
            {
                if (!aliveWeak.lock())
                    return;
                if (impl_->onInteracted)
                    impl_->onInteracted();
                const auto asString = data.as<std::string>();
                if (impl_->captureMode == Persistence::HistoryCaptureMode::simple)
                    impl_->typedLineBuffer.feed(asString);
                write(asString, true);
            },
            std::placeholders::_1
        )
    );

    if (impl_->captureMode == Persistence::HistoryCaptureMode::smart)
    {
        impl_->oscHandlerDisposable = terminalUtility().call<Nui::val>(
            "registerOscHandler",
            impl_->termId,
            ShellIntegration::oscCode,
            Nui::bind(
                [this, aliveWeak = std::weak_ptr<bool>(impl_->alive)](Nui::val payload)
                {
                    if (!aliveWeak.lock())
                        return;
                    if (!payload.isString())
                        return;
                    const auto command = ShellIntegration::commandFromOscPayload(payload.as<std::string>());
                    if (command && impl_->onCommandExecuted)
                        impl_->onCommandExecuted(*command);
                },
                std::placeholders::_1
            )
        );
    }

    impl_->onInteractionDisposable = terminalUtility().call<Nui::val>(
        "registerInteractionListener",
        impl_->termId,
        Nui::bind(
            [this, aliveWeak = std::weak_ptr<bool>(impl_->alive)](Nui::val)
            {
                if (!aliveWeak.lock())
                    return;
                if (impl_->onInteracted)
                    impl_->onInteracted();
            },
            std::placeholders::_1
        )
    );

    impl_->onResizeDisposable = term.call<Nui::val>(
        "onResize",
        Nui::bind(
            [this, aliveWeak = std::weak_ptr<bool>(impl_->alive)](Nui::val obj)
            {
                if (!aliveWeak.lock())
                    return;
                if (auto* channel = impl_->channel(); channel)
                    channel->resize(obj["cols"].as<int>(), obj["rows"].as<int>());
            },
            std::placeholders::_1
        )
    );

    if (!impl_->writeCache.empty())
        write("", false);

    onOpen(true, "");
}

void TerminalChannel::write(std::string const& data, bool isUserInput)
{
    impl_->doWrite(data, isUserInput, {});
}
void TerminalChannel::writeOutput(std::string const& data, Utility::OutputReceipt receipt)
{
    impl_->doWrite(data, false, std::move(receipt));
}
void TerminalChannel::writeStderr(std::string const& data, Utility::OutputReceipt receipt)
{
    impl_->doWrite(data, false, std::move(receipt));
}
void TerminalChannel::pasteAsUser(std::string const& text, bool execute)
{
    auto term = impl_->terminal();
    if (term.isUndefined())
    {
        Log::error("Failed to get terminal with id to paste into it: '{}", impl_->termId);
        return;
    }
    terminalUtility().call<void>("pasteIntoTerminal", impl_->termId, text);
    if (execute)
        term.call<void>("input", std::string{"\r"}, true);
}
void TerminalChannel::focus()
{
    if (!isOpen())
        return;
    if (impl_->terminal().isUndefined())
    {
        Log::error("Failed to get terminal with id to focus it: '{}", impl_->termId);
        return;
    }
    terminalUtility().call<void>("focusTerminal", impl_->termId);
}
void TerminalChannel::dispose(std::function<void()> onComplete, bool closeBackendChannel)
{
    if (impl_->termId.empty())
        return onComplete();

    auto cleanupFrontendChannel = [this, onComplete = std::move(onComplete)]()
    {
        impl_->cancelEchoRelease();
        // Deregister our Nui::bind onData / onResize listeners FIRST so xterm
        // can't fire them during its own dispose and so the JS emitter drops
        // its last reference to the C++ std::function — otherwise the functor
        // stays alive past the session, its `this` capture becomes dangling,
        // and the next stray event call crashes with
        // `getWasmTableEntry(index) is not a function`.
        if (!impl_->onDataDisposable.isUndefined() && !impl_->onDataDisposable.isNull())
        {
            impl_->onDataDisposable.call<void>("dispose");
            impl_->onDataDisposable = Nui::val::undefined();
        }
        if (!impl_->onResizeDisposable.isUndefined() && !impl_->onResizeDisposable.isNull())
        {
            impl_->onResizeDisposable.call<void>("dispose");
            impl_->onResizeDisposable = Nui::val::undefined();
        }
        if (!impl_->oscHandlerDisposable.isUndefined() && !impl_->oscHandlerDisposable.isNull())
        {
            impl_->oscHandlerDisposable.call<void>("dispose");
            impl_->oscHandlerDisposable = Nui::val::undefined();
        }
        if (!impl_->onInteractionDisposable.isUndefined() && !impl_->onInteractionDisposable.isNull())
        {
            impl_->onInteractionDisposable.call<void>("dispose");
            impl_->onInteractionDisposable = Nui::val::undefined();
        }

        auto term = impl_->terminal();
        if (term.isUndefined())
        {
            Log::error("Failed to get terminal with id to dispose it: '{}", impl_->termId);
            onComplete();
            return;
        }
        Log::info("Disposing terminal channel with id: '{}'", impl_->termId);
        terminalUtility().call<void>("disposeTerminal", impl_->termId);
        impl_->termId.clear();
        impl_->channelId.invalidate();
        onComplete();
    };

    if (impl_->engine && closeBackendChannel)
    {
        Log::info("Disposing channel backend for channel id: '{}'", impl_->channelId.value());
        impl_->engine->closeChannel(
            impl_->channelId,
            [cleanupFrontendChannel = std::move(cleanupFrontendChannel)]()
            {
                cleanupFrontendChannel();
            }
        );
    }
    else
    {
        Log::info("Disposing channel without closing backend channel for id: '{}'", impl_->termId);
        cleanupFrontendChannel();
    }
}

bool TerminalChannel::isOpen() const
{
    return !impl_->termId.empty();
}

void TerminalChannel::setOnCommandExecuted(std::function<void(std::string const&)> onCommandExecuted)
{
    impl_->onCommandExecuted = std::move(onCommandExecuted);
}

void TerminalChannel::setOnInteracted(std::function<void()> onInteracted)
{
    impl_->onInteracted = std::move(onInteracted);
}

void TerminalChannel::installShellIntegration(std::string const& bootstrapLine, std::size_t echoes)
{
    if (impl_->captureMode != Persistence::HistoryCaptureMode::smart)
        return;
    if (bootstrapLine.empty())
        return;

    // Goes through the same path a keystroke takes, so it reaches the shell's stdin no matter
    // whether the transport is ssh or a local pty. The leading space keeps the line out of the
    // shell's own history where the shell is configured to ignore space prefixed commands.
    const auto line = " " + bootstrapLine;

    // Arm the echo filter before writing, the tty may answer faster than the next statement runs.
    impl_->echoSuppressor.arm(line, echoes);

    write(line + "\n", true);
}
