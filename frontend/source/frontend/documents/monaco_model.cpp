#include <frontend/documents/monaco_model.hpp>

#include <nui/frontend/utility/functions.hpp>

#include <utility>

namespace Documents
{
    namespace
    {
        Nui::val codeEditorUtility()
        {
            return Nui::val::global("codeEditor");
        }

        std::string endOfLineOf(TextDocument::LineEnding lineEnding)
        {
            return lineEnding == TextDocument::LineEnding::CrLf ? "\r\n" : "\n";
        }
    }

    MonacoModel::MonacoModel(
        std::string const& text,
        std::string const& language,
        TextDocument::LineEnding lineEnding,
        std::function<void(bool dirty)> onDirtyChange
    )
        : model_{codeEditorUtility().call<Nui::val>(
              "createModel",
              text,
              language,
              endOfLineOf(lineEnding)
          )}
        , onDirtyChange_{std::move(onDirtyChange)}
        , savedVersion_{version()}
    {
        changeSubscription_ = model_.call<Nui::val>(
            "onDidChangeContent",
            Nui::bind(
                [this](Nui::val const&)
                {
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

    void MonacoModel::replaceSaved(std::string const& text, TextDocument::LineEnding lineEnding)
    {
        codeEditorUtility().call<void>("replaceText", model_, text, endOfLineOf(lineEnding));
        markSaved(version());
    }

    Nui::val MonacoModel::attach(Nui::val const& host, bool readOnly) const
    {
        auto options = Nui::val::object();
        options.set("readOnly", readOnly);
        return codeEditorUtility().call<Nui::val>("attach", host, model_, options);
    }

    void MonacoModel::updateDirty()
    {
        const auto dirty = version() != savedVersion_;
        if (dirty == dirty_)
            return;
        dirty_ = dirty;
        if (onDirtyChange_)
            onDirtyChange_(dirty_);
    }
}
