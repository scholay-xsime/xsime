#include "lexicon_pane.hpp"
#include "built_in_ai.hpp"

namespace rimes::desktop {
struct LexiconPane::Impl {
    GtkWindow* parent;
    LexiconHost& host;
    std::function<void(const std::string&)> review, feedback;
    lx::Storage storage;
    GtkWidget* root = Class(Column(8), "lexicon-pane");
    GtkCssProvider* css = gtk_css_provider_new();
    std::vector<GtkWidget*> transfers; // off while one runs
    bool working = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    Impl(GtkWindow* window, LexiconHost& owner, std::function<void(const std::string&)> open, std::function<void(const std::string&)> say)
        : parent(window), host(owner), review(std::move(open)), feedback(std::move(say)), storage(owner.root) {
        g_object_ref_sink(root);
        gtk_widget_set_margin_top(root, 24);
        const auto accent = host.preferences.Color("accentGreen"), border = host.preferences.Color("textMuted");
        // The tick is drawn below: the theme's is an SVG, and not every system can load one.
        const auto rules = ".lexicon-pane check { min-width: 14px; min-height: 14px; margin: 0 6px 0 0; border: 1px solid " + border +
            "; border-radius: 4px; background: transparent; box-shadow: none; -gtk-icon-source: none; }"
            ".lexicon-pane check:checked { background: " + accent + "; border-color: " + accent + "; }"
            ".lexicon-pane checkbutton:disabled { opacity: 0.55; }";
        gtk_css_provider_load_from_data(css, rules.c_str(), -1, nullptr);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
        Build();
    }
    ~Impl() {
        *alive = false;
        gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css));
        g_object_unref(css);
        gtk_widget_destroy(root);
        g_object_unref(root);
    }
    // Controls rebuild the page; never from inside their own signal.
    void Rebuild() {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer data) -> gboolean {
            const auto& [life, self] = *static_cast<std::pair<std::weak_ptr<bool>, Impl*>*>(data);
            if (const auto alive = life.lock(); alive && *alive) self->Build();
            return G_SOURCE_REMOVE;
        }, new std::pair<std::weak_ptr<bool>, Impl*>(alive, this), +[](gpointer data) { delete static_cast<std::pair<std::weak_ptr<bool>, Impl*>*>(data); });
    }
    void Build() {
        Clear(root);
        transfers.clear();
        for (const auto& lexicon : lx::MacLexicons()) Add(root, Card(lexicon));
        Scoring();
        gtk_widget_show_all(root);
    }
    GtkWidget* Card(const lx::Lexicon& lexicon) {
        const bool present = storage.HasDictionary(lexicon.dictionary);
        auto* card = Class(Row(6), "card");
        gtk_widget_set_size_request(card, 650, 46);
        auto* name = Label(lexicon.title, "name");
        gtk_widget_set_margin_start(name, 11);
        gtk_widget_set_tooltip_text(name, lexicon.detail);
        Add(card, name);
        Add(card, Label(present ? "学习库已建立" : "尚未建立学习库", present ? "connector-ready" : "connector-unavailable"));
        auto* actions = Row(6);
        gtk_widget_set_valign(actions, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_end(actions, 10);
        const auto button = [&](const char* title, std::function<void()> work) {
            auto* result = Button(title, std::move(work));
            atk_object_set_name(gtk_widget_get_accessible(result), (std::string(title) + " " + lexicon.title).c_str());
            Add(actions, result);
            return result;
        };
        gtk_widget_set_tooltip_text(button("回顾…", [this, &lexicon] { review(lexicon.dictionary); }), "按天查看新学的词，可删除误学词并撤销");
        transfers.push_back(button("导入学习…", [this, &lexicon] { Import(lexicon); }));
        auto* save = button("导出学习…", [this, &lexicon] { Export(lexicon); });
        if (present) transfers.push_back(save);
        else gtk_widget_set_sensitive(save, FALSE);
        for (auto* item : transfers) gtk_widget_set_sensitive(item, !working);
        gtk_box_pack_end(GTK_BOX(card), actions, FALSE, FALSE, 0);
        return card;
    }

    // MARK: Import and export
    std::string Pick(const std::string& title, const char* action, const std::string& name) {
        const bool save = !name.empty();
        auto* dialog = gtk_file_chooser_dialog_new(title.c_str(), parent, save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
            "取消", GTK_RESPONSE_CANCEL, action, GTK_RESPONSE_ACCEPT, nullptr);
        if (save) {
            gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), name.c_str());
            gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
        }
        std::string result;
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
            if (auto* path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog))) {
                result = path;
                g_free(path);
            }
        gtk_widget_destroy(dialog);
        return result;
    }
    void Run(const lx::Lexicon& lexicon, lx::Request::Kind kind, const std::string& path) {
        lx::Request request;
        request.kind = kind;
        request.id = runtime::RandomID();
        request.dictionary = lexicon.dictionary;
        const bool import = kind == lx::Request::Kind::Import;
        working = true;
        for (auto* item : transfers) gtk_widget_set_sensitive(item, FALSE);
        host.run(std::move(request), import ? path : "", import ? "" : path, [this, life = alive, import](Json value) {
            if (!*life) return;
            working = false;
            Build();
            const std::string message = value.at("message");
            if (value.at("ok")) feedback(message);
            else host.alert(parent, import ? "学习词库导入失败" : "学习词库导出失败", message);
        });
    }
    void Import(const lx::Lexicon& lexicon) {
        if (host.rendering) return;
        const auto path = Pick(std::string("导入") + lexicon.name, "选择并导入", "");
        if (path.empty() || !host.confirm(parent, std::string("合并到") + lexicon.name + "？",
                                          "Rime 会短暂收束当前组字并重新建立输入会话；已有词频不会被清空。", "导入并合并")) return;
        Run(lexicon, lx::Request::Kind::Import, path);
    }
    void Export(const lx::Lexicon& lexicon) {
        if (host.rendering) return;
        const auto path = Pick(std::string("导出") + lexicon.name, "导出", lx::SuggestedFileName("XSIME", lexicon.key));
        if (!path.empty()) Run(lexicon, lx::Request::Kind::Export, path);
    }

    // MARK: Scoring
    void Set(const std::string& name, const Json& value) {
        try { host.preferences.Set(name, value); }
        catch (const std::exception&) { feedback("设置没有保存，请检查数据文件夹的权限。"); }
        if (name == "scoringEnabled" || name == "scoringConnector") Rebuild();
    }
    struct Control { Impl* self; std::string field; std::vector<Json> values; };
    GtkWidget* Check(const std::string& title, const char* field, const Json& fields, bool enabled = true) {
        auto* box = gtk_check_button_new_with_label(title.c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(box), fields.at(field).get<bool>());
        gtk_widget_set_sensitive(box, enabled);
        gtk_widget_set_halign(box, GTK_ALIGN_START);
        g_signal_connect_after(box, "draw", G_CALLBACK(+[](GtkWidget* box, cairo_t* cr, gpointer) -> gboolean {
            if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(box))) return FALSE;
            const double middle = gtk_widget_get_allocated_height(box) / 2.0;
            cairo_set_source_rgba(cr, 1, 1, 1, 1);
            cairo_set_line_width(cr, 2);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_move_to(cr, 4.5, middle + 0.5);
            cairo_line_to(cr, 7, middle + 3);
            cairo_line_to(cr, 11.5, middle - 3);
            cairo_stroke(cr);
            return FALSE;
        }), nullptr);
        g_signal_connect_data(box, "toggled", G_CALLBACK(+[](GtkToggleButton* button, gpointer data) {
            const auto* control = static_cast<Control*>(data);
            control->self->Set(control->field, gtk_toggle_button_get_active(button) != FALSE);
        }), new Control{this, field, {}}, +[](gpointer data, GClosure*) { delete static_cast<Control*>(data); }, GConnectFlags(0));
        return box;
    }
    GtkWidget* Choice(const char* name, const char* field, const std::vector<std::pair<Json, std::string>>& choices, const Json& fields, bool enabled) {
        auto* box = gtk_combo_box_text_new();
        atk_object_set_name(gtk_widget_get_accessible(box), name);
        auto* control = new Control{this, field, {}};
        for (const auto& [value, title] : choices) {
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(box), title.c_str());
            if (value == fields.at(field)) gtk_combo_box_set_active(GTK_COMBO_BOX(box), static_cast<int>(control->values.size()));
            control->values.push_back(value);
        }
        gtk_widget_set_sensitive(box, enabled);
        g_signal_connect_data(box, "changed", G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
            const auto* control = static_cast<Control*>(data);
            const auto index = gtk_combo_box_get_active(box);
            if (index >= 0) control->self->Set(control->field, control->values[static_cast<std::size_t>(index)]);
        }), control, +[](gpointer data, GClosure*) { delete static_cast<Control*>(data); }, GConnectFlags(0));
        return box;
    }
    std::vector<std::pair<Json, std::string>> FieldChoices(const char* id) {
        std::vector<std::pair<Json, std::string>> result;
        for (const auto& field : runtime::PluginFields(lx::kPluginID, runtime::ConfigurationStore(host.root / "configuration").Load()))
            if (field.id == id) for (const auto& [value, title] : field.choices) result.emplace_back(value, title);
        return result;
    }
    void Scoring() {
        const auto fields = host.preferences.Load();
        const auto connector = host.connector();
        const bool enabled = fields.at("scoringEnabled");
        auto* title = Label("评分初筛（可选）", "name");
        gtk_widget_set_margin_top(title, 16);
        Add(root, title);
        Add(root, Check("允许把学习词发送给 " + connector.service.name + " 评分", "scoringEnabled", fields));
        auto* options = Row(8);
        Add(options, Label("AI 连接器"));
        Add(options, Choice("AI 连接器", "scoringConnector", FieldChoices("scoringConnector"), fields, enabled));
        if (connector.id != "openai-compatible") {
            const auto* field = connector.id == "claude-code-cli" ? "scoringClaudeModel" : "scoringModel";
            Add(options, Label("模型"));
            Add(options, Choice("模型", field, FieldChoices(field), fields, enabled));
        }
        std::vector<std::pair<Json, std::string>> batches, limits;
        for (const auto size : lx::kBatchSizes) batches.emplace_back(size, "每批 " + std::to_string(size) + " 个");
        for (const auto size : lx::kRoundLimits) limits.emplace_back(size, "每轮最多 " + std::to_string(size) + " 个");
        Add(options, Choice("每批", "scoringBatchSize", batches, fields, enabled));
        Add(options, Choice("每轮最多", "scoringRoundLimit", limits, fields, enabled));
        Add(root, options);
        auto* exclusions = Row(14);
        Add(exclusions, Check("含数字的词留在本机", "scoringExcludesDigits", fields, enabled));
        Add(exclusions, Check("含英文字母的词留在本机", "scoringExcludesLatin", fields, enabled));
        Add(exclusions, Check("超过 " + std::to_string(lx::kLongWordLength) + " 个字的词留在本机", "scoringExcludesLong", fields, enabled));
        Add(root, exclusions);
    }
};

LexiconPane::LexiconPane(GtkWindow* parent, LexiconHost& host, std::function<void(const std::string&)> review, std::function<void(const std::string&)> feedback)
    : impl_(std::make_unique<Impl>(parent, host, std::move(review), std::move(feedback))) {}
LexiconPane::~LexiconPane() = default;
GtkWidget* LexiconPane::Widget() const { return impl_->root; }
} // namespace rimes::desktop
