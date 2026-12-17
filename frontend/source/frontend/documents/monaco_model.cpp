#include <frontend/documents/monaco_model.hpp>
#include <frontend/monaco_glue.hpp>

#include <nui/frontend/utility/functions.hpp>

#include <utility>

namespace Documents
{
    namespace
    {
        using MonacoGlue::codeEditorUtility;

        std::string endOfLineOf(TextDocument::LineEnding lineEnding)
        {
            return lineEnding == TextDocument::LineEnding::CrLf ? "\r\n" : "\n";
        }

        std::string whitespaceOf(Persistence::EditorWhitespace whitespace)
        {
            switch (whitespace)
            {
                case Persistence::EditorWhitespace::None:
                    return "none";
                case Persistence::EditorWhitespace::Boundary:
                    return "boundary";
                case Persistence::EditorWhitespace::Trailing:
                    return "trailing";
                case Persistence::EditorWhitespace::All:
                    return "all";
                case Persistence::EditorWhitespace::Selection:
                    break;
            }
            return "selection";
        }
    }

    Nui::val monacoSettingsOf(Persistence::EditorOptions const& options)
    {
        auto settings = Nui::val::object();
        settings.set("fontFamily", options.fontFamily);
        settings.set("fontSize", options.fontSize);
        settings.set("tabSize", options.tabSize);
        settings.set("insertSpaces", options.insertSpaces);
        settings.set("wordWrap", std::string{options.wordWrap ? "on" : "off"});
        settings.set("renderWhitespace", whitespaceOf(options.renderWhitespace));
        return settings;
    }

    MonacoModel::MonacoModel(
        std::string const& text,
        std::string const& language,
        TextDocument::LineEnding lineEnding,
        std::function<void(bool dirty)> onDirtyChange,
        std::function<void(TextDocument::LineEnding)> onLineEndingChange,
        std::function<void(Nui::val const& event)> onContentChange
    )
        : model_{codeEditorUtility().call<Nui::val>("createModel", text, language, endOfLineOf(lineEnding))}
        , onDirtyChange_{std::move(onDirtyChange)}
        , onLineEndingChange_{std::move(onLineEndingChange)}
        , onContentChange_{std::move(onContentChange)}
        , savedVersion_{version()}
        , lineEnding_{lineEnding}
    {
        changeSubscription_ = model_.call<Nui::val>(
            "onDidChangeContent",
            Nui::bind(
                [this](Nui::val const& event)
                {
                    if (onContentChange_)
                        onContentChange_(event);
                    updateLineEnding(event);
                    updateDirty();
                },
                std::placeholders::_1
            )
        );
    }

    MonacoModel::~MonacoModel()
    {
        changeSubscription_.call<void>("dispose");
        model_.call<void>("dispose");
    }

    std::string MonacoModel::text() const
    {
        return model_.call<std::string>("getValue");
    }

    bool MonacoModel::dirty() const
    {
        return dirty_;
    }

    int MonacoModel::version() const
    {
        return model_.call<int>("getAlternativeVersionId");
    }

    void MonacoModel::markSaved(int version)
    {
        savedVersion_ = version;
        updateDirty();
    }

    void MonacoModel::markUnsaved()
    {
        savedVersion_ = std::nullopt;
        updateDirty();
    }

    void MonacoModel::replaceSaved(std::string const& text, TextDocument::LineEnding lineEnding)
    {
        codeEditorUtility().call<void>("replaceText", model_, text, endOfLineOf(lineEnding));
        markSaved(version());
    }

    void MonacoModel::setLanguage(std::string const& language)
    {
        codeEditorUtility().call<void>("setModelLanguage", model_, language);
    }

    void MonacoModel::pushLineEnding(TextDocument::LineEnding lineEnding)
    {
        codeEditorUtility().call<void>("pushEndOfLine", model_, endOfLineOf(lineEnding));
    }

    Nui::val MonacoModel::attach(Nui::val const& host, bool readOnly, Nui::val const& settings) const
    {
        auto options = Nui::val::object();
        options.set("readOnly", readOnly);
        options.set("settings", settings);
        return codeEditorUtility().call<Nui::val>("attach", host, model_, options);
    }

    Nui::val const& MonacoModel::handle() const
    {
        return model_;
    }

    void MonacoModel::updateLineEnding(Nui::val const& event)
    {
        const auto lineEnding =
            event["eol"].as<std::string>() == "\r\n" ? TextDocument::LineEnding::CrLf : TextDocument::LineEnding::Lf;
        if (lineEnding == lineEnding_)
            return;
        lineEnding_ = lineEnding;
        if (onLineEndingChange_)
            onLineEndingChange_(lineEnding_);
    }

    void MonacoModel::updateDirty()
    {
        const auto dirty = savedVersion_ != version();
        if (dirty == dirty_)
            return;
        dirty_ = dirty;
        if (onDirtyChange_)
            onDirtyChange_(dirty_);
    }
}
