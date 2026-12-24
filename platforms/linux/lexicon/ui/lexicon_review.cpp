#include "lexicon_review.hpp"
#include "../../product_brand.hpp"
#include <gdk/gdkkeysyms.h>
#include <unordered_map>

namespace rimes::desktop {
namespace {
namespace tx = lx::text;
enum { kWord, kCode, kCount, kScoreText, kChange, kWordColor, kScoreColor, kChangeColor, kBackground, kColumns };
GtkWidget* Named(GtkWidget* widget, const char* name) {
    atk_object_set_name(gtk_widget_get_accessible(widget), name);
    return widget;
}
// The order of the person's language, with numbers inside words by value.
lx::Compare LocaleOrder() {
    auto keys = std::make_shared<std::unordered_map<std::string, std::string>>();
    const auto key = [keys](const std::string& text) -> const std::string& {
        auto found = keys->find(text);
        if (found == keys->end()) {
            auto* value = g_utf8_collate_key_for_filename(text.c_str(), static_cast<gssize>(text.size()));
            found = keys->emplace(text, value).first;
            g_free(value);
        }
        return found->second;
    };
    return [key](const std::string& a, const std::string& b) { return key(a).compare(key(b)); };
}
} // namespace

struct LexiconReview::Impl {
    LexiconHost& host;
    lx::Storage storage;
    const lx::Lexicon* lexicon = &lx::MacLexicons().front();
    lx::Library library;
    std::vector<lx::Section> sections;
    std::vector<lx::Row> rows, visible;
    lx::Filter filter = lx::Filter::Everything;
    std::optional<lx::Sort> sort;
    std::string notice;
    bool updating = false, working = false;
    std::optional<lx::ScoringRound> round;
    LexiconConnector receiver;
    std::shared_ptr<std::atomic<bool>> cancelled;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    GtkCssProvider* css = gtk_css_provider_new();
    GtkWidget *window = nullptr, *dictionaries = nullptr, *record = nullptr, *status = nullptr, *capture = nullptr, *section_list = nullptr,
              *words = nullptr, *empty = nullptr, *count = nullptr, *score = nullptr, *delete_highest = nullptr, *remove = nullptr,
              *undo = nullptr, *footer = nullptr;
    GtkListStore *section_rows = gtk_list_store_new(1, G_TYPE_STRING),
                 *word_rows = gtk_list_store_new(kColumns, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                                 G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    std::vector<GtkWidget*> filters;
    std::vector<GtkTreeViewColumn*> columns;

    explicit Impl(LexiconHost& owner) : host(owner), storage(owner.root) { Build(); }
    ~Impl() {
        *alive = false;
        if (cancelled) cancelled->store(true);
        gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css));
        g_object_unref(css);
        gtk_widget_destroy(window);
        g_object_unref(section_rows);
        g_object_unref(word_rows);
    }

    // MARK: Data
    const lx::Section* Selected() const {
        GtkTreeIter row;
        if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(section_list)), nullptr, &row)) return nullptr;
        auto* path = gtk_tree_model_get_path(GTK_TREE_MODEL(section_rows), &row);
        const auto index = static_cast<std::size_t>(gtk_tree_path_get_indices(path)[0]);
        gtk_tree_path_free(path);
        return index < sections.size() ? &sections[index] : nullptr;
    }
    std::vector<lx::Row> SelectedWords() const {
        std::vector<lx::Row> result;
        auto* list = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(GTK_TREE_VIEW(words)), nullptr);
        for (auto* item = list; item; item = item->next) {
            const auto index = static_cast<std::size_t>(gtk_tree_path_get_indices(static_cast<GtkTreePath*>(item->data))[0]);
            if (index < visible.size()) result.push_back(visible[index]);
        }
        g_list_free_full(list, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
        return result;
    }
    void Refresh() {
        const auto* previous = Selected();
        const auto kept = previous ? std::optional<lx::Section>(*previous) : std::nullopt;
        library = lx::ReadLibrary(lexicon->dictionary, storage.Reader());
        sections = lx::Sections(library, lx::DayOf(lx::Now()), lx::LocalTimeOf);
        updating = true;
        for (std::size_t i = 0; i < lx::MacLexicons().size(); ++i)
            if (&lx::MacLexicons()[i] == lexicon) gtk_combo_box_set_active(GTK_COMBO_BOX(dictionaries), static_cast<int>(i));
        const bool daily = host.preferences.Load().at("recordsDaily");
        gtk_switch_set_active(GTK_SWITCH(record), daily);
        gtk_label_set_text(GTK_LABEL(status), tx::Status(library.header, daily, lx::LocalTimeOf).c_str());
        gtk_list_store_clear(section_rows);
        int selected = sections.empty() ? -1 : 0;
        const auto muted = host.preferences.Color("textMuted");
        for (std::size_t i = 0; i < sections.size(); ++i) {
            auto* text = g_markup_printf_escaped("<span size='9216' weight='600'>%s</span>\n<span size='7680' foreground='%s'>%s</span>",
                                                 sections[i].title.c_str(), muted.c_str(), sections[i].detail.c_str());
            gtk_list_store_insert_with_values(section_rows, nullptr, -1, 0, text, -1);
            g_free(text);
            if (kept && kept->kind == sections[i].kind && kept->key == sections[i].key) selected = static_cast<int>(i);
        }
        if (selected >= 0) {
            auto* path = gtk_tree_path_new_from_indices(selected, -1);
            gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(section_list)), path);
            gtk_tree_path_free(path);
        }
        updating = false;
        ShowSection();
    }
    void ShowSection() {
        const auto* section = Selected();
        rows = section ? lx::Rows(library, *section, LocaleOrder()) : std::vector<lx::Row>();
        ShowWords();
    }
    void ShowWords() {
        visible = lx::Visible(rows, filter, sort, LocaleOrder());
        const auto color = [&](const char* name) { return host.preferences.Color(name); };
        const auto primary = color("textPrimary"), muted = color("textMuted"), accent = color("accentText"), warning = color("warningText"),
                   even = color("surfaceSecondary"), odd = color("surfaceTertiary");
        updating = true;
        // Detached while filling: a person can have tens of thousands of words.
        gtk_tree_view_set_model(GTK_TREE_VIEW(words), nullptr);
        gtk_list_store_clear(word_rows);
        for (std::size_t i = 0; i < visible.size(); ++i) {
            const auto& row = visible[i];
            const auto& plain = row.is_deleted ? muted : primary;
            gtk_list_store_insert_with_values(word_rows, nullptr, -1, kWord, row.key.word.c_str(), kCode, row.key.code.c_str(), kCount,
                std::to_string(row.count).c_str(), kScoreText, row.score ? std::to_string(*row.score).c_str() : "—", kChange, row.change.c_str(),
                kWordColor, plain.c_str(), kScoreColor, (!row.is_deleted && row.score.value_or(0) >= 4 ? warning : plain).c_str(),
                kChangeColor, (!row.is_deleted && row.is_new ? accent : plain).c_str(), kBackground, (i % 2 ? odd : even).c_str(), -1);
        }
        gtk_tree_view_set_model(GTK_TREE_VIEW(words), GTK_TREE_MODEL(word_rows));
        updating = false;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const bool sorted = sort && static_cast<std::size_t>(sort->column) == i;
            gtk_tree_view_column_set_sort_indicator(columns[i], sorted);
            if (sorted) gtk_tree_view_column_set_sort_order(columns[i], sort->ascending ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING);
        }
        for (std::size_t i = 0; i < filters.size(); ++i) {
            auto* style = gtk_widget_get_style_context(filters[i]);
            if (static_cast<std::size_t>(filter) == i) gtk_style_context_add_class(style, "selected");
            else gtk_style_context_remove_class(style, "selected");
        }
        gtk_label_set_text(GTK_LABEL(count), (tx::Number(visible.size()) + " 个词").c_str());
        gtk_label_set_text(GTK_LABEL(empty), tx::Empty(!sections.empty(), !rows.empty(), gtk_switch_get_active(GTK_SWITCH(record))).c_str());
        gtk_widget_set_visible(empty, visible.empty());
        gtk_label_set_text(GTK_LABEL(footer), (round ? tx::ScoringProgress(*round) : notice.empty() ? std::string(tx::kFooter) : notice).c_str());
        ShowActions();
    }
    void ShowActions() {
        const auto actions = lx::ActionsFor(library, Selected(), visible, SelectedWords(), host.preferences.Scoring().enabled, round.has_value());
        const auto show = [&](GtkWidget* button, bool shown, bool possible) {
            gtk_widget_set_visible(button, shown);
            gtk_widget_set_sensitive(button, possible && !working);
        };
        show(remove, actions.show_delete, actions.can_delete);
        show(undo, actions.show_undo, actions.can_undo);
        show(score, actions.show_score, true);
        gtk_button_set_label(GTK_BUTTON(score), round ? tx::kStopScoring : tx::kScore);
        show(delete_highest, actions.show_delete_highest, actions.can_delete_highest);
        gtk_widget_set_sensitive(capture, gtk_switch_get_active(GTK_SWITCH(record)) && !working);
        gtk_widget_set_sensitive(record, !working);
        gtk_widget_set_sensitive(dictionaries, !working && !round); // a round belongs to one dictionary
    }

    // MARK: Requests to the input method
    void Run(lx::Request request, const char* failure) {
        if (working) return;
        request.id = runtime::RandomID();
        request.dictionary = lexicon->dictionary;
        working = true;
        ShowActions();
        host.run(std::move(request), "", "", [this, life = alive, failure](Json value) {
            if (!*life) return;
            working = false;
            const bool ok = value.at("ok");
            const std::string message = value.at("message");
            if (ok && !message.empty()) notice = message;
            Refresh();
            if (!ok) host.alert(GTK_WINDOW(window), failure, message);
        });
    }
    void Capture() {
        lx::Request request;
        request.kind = lx::Request::Kind::Capture;
        Run(request, tx::kCaptureFailed);
    }
    void Delete(std::vector<lx::Key> keys, bool highest) {
        if (keys.empty() || round || working) return;
        if (!host.confirm(GTK_WINDOW(window), tx::DeleteTitle(keys.size(), highest), tx::kDeleteDetail, "删除")) return;
        lx::Request request;
        request.kind = lx::Request::Kind::Delete;
        request.words = std::move(keys);
        Run(request, tx::kDeleteFailed);
    }
    void DeleteSelected() {
        if (const auto* section = Selected()) Delete(lx::Deletable(*section, SelectedWords()), false);
    }
    void Undo() {
        const auto* section = Selected();
        if (!section || section->kind != lx::SectionKind::Deletion || round) return;
        lx::Request request;
        request.kind = lx::Request::Kind::Undo;
        request.round = section->key;
        Run(request, tx::kUndoFailed);
    }

    // MARK: Scoring
    void Score() {
        if (round) {
            round->Cancel();
            return EndScoring();
        }
        const auto preferences = host.preferences.Scoring();
        if (!preferences.enabled) return;
        const auto candidates = lx::ScoringCandidates(library, preferences, static_cast<std::size_t>(preferences.round_limit));
        if (candidates.empty()) { notice = tx::kNothingToScore; return ShowWords(); }
        receiver = host.connector();
        if (!receiver.unavailable.empty()) { notice = tx::ScoringUnavailable(receiver.unavailable); return ShowWords(); }
        if (!host.confirm(GTK_WINDOW(window), tx::ScoringTitle(candidates.size(), receiver.service),
                          tx::ScoringDetail(candidates.size(), preferences.batch_size, receiver.model, receiver.service), "发送并评分")) return;
        notice.clear();
        round.emplace(lx::ScoringRoundID(lx::LocalTimeOf(lx::Now())), lexicon->dictionary, candidates, receiver.model, preferences.batch_size);
        SendBatch();
    }
    void SendBatch() {
        // The consent and the receiver are those of the dialog, for every batch.
        const auto now = host.connector();
        if (!host.enabled(lx::kPluginID) || !host.preferences.Scoring().enabled || now.id != receiver.id ||
            now.service.route != receiver.service.route || !now.unavailable.empty()) round->Cancel();
        if (round->State() != lx::ScoringRound::Status::Running) return EndScoring();
        ShowWords();
        cancelled = std::make_shared<std::atomic<bool>>(false);
        struct Answer { std::weak_ptr<bool> life; Impl* self; std::shared_ptr<std::atomic<bool>> cancelled; std::string text, error; };
        const LexiconAnswer receive = [this, life = std::weak_ptr<bool>(alive), flag = cancelled](std::string text, std::string error) {
            g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer data) -> gboolean {
                auto* answer = static_cast<Answer*>(data);
                const auto life = answer->life.lock();
                if (life && *life && !answer->cancelled->load()) answer->self->Receive(answer->text, answer->error);
                return G_SOURCE_REMOVE;
            }, new Answer{life, this, flag, std::move(text), std::move(error)}, +[](gpointer data) { delete static_cast<Answer*>(data); });
        };
        try { host.ask(receiver, round->Prompt(), cancelled, receive); }
        catch (const std::exception&) { receive("", "连接器没有响应，请稍后再试。"); }
    }
    void Receive(const std::string& text, std::string error) {
        if (!round) return;
        if (!error.empty()) {
            const std::string stop = "。";
            if (error.size() > stop.size() && error.compare(error.size() - stop.size(), stop.size(), stop) == 0) error.resize(error.size() - stop.size());
            round->Fail(error);
            return EndScoring();
        }
        try {
            storage.Write(round->Accept(text, storage.Read(lx::Files(lexicon->dictionary).Scores(), lx::kScoresLimit), lx::Now()));
            round->Saved();
        } catch (const lx::Failure& failure) { round->Fail(failure.what()); }
        Refresh();
        SendBatch();
    }
    void EndScoring() {
        if (cancelled) cancelled->store(true);
        notice = tx::ScoringResult(*round);
        if (round->State() == lx::ScoringRound::Status::Finished && !receiver.service.notice_place.empty()) {
            try { host.notify(tx::kScoringNoticeTitle, tx::ScoringNotice(lexicon->name, *round)); }
            catch (const std::exception&) {} // the scores are saved, the footer says so
        }
        round.reset();
        Refresh();
    }

    // MARK: Build
    GtkWidget* Table(GtkWidget* view, GtkWidget* over = nullptr) {
        auto* scroll = Class(gtk_scrolled_window_new(nullptr, nullptr), "lexicon-table");
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(scroll), view);
        if (!over) return scroll;
        auto* overlay = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(overlay), scroll);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), over);
        gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), over, TRUE);
        return overlay;
    }
    void Build() {
        window = host.rendering ? gtk_offscreen_window_new() : gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window), tx::kWindowTitle);
        gtk_window_set_default_size(GTK_WINDOW(window), 860, 560);
        gtk_widget_set_size_request(window, host.rendering ? 860 : 680, host.rendering ? 560 : 420);
        gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
        g_signal_connect(window, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), nullptr);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
        auto* root = Class(Column(10), "lexicon-review");
        gtk_container_add(GTK_CONTAINER(window), root);

        auto* header = Row(8);
        dictionaries = Named(gtk_combo_box_text_new(), "学习词库");
        for (const auto& item : lx::MacLexicons()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(dictionaries), item.name);
        g_signal_connect(dictionaries, "changed", G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            const auto index = gtk_combo_box_get_active(box);
            if (!self->updating && index >= 0) self->Choose(lx::MacLexicons()[static_cast<std::size_t>(index)]);
        }), this);
        record = Named(gtk_switch_new(), tx::kRecordDaily);
        gtk_widget_set_valign(record, GTK_ALIGN_CENTER);
        g_signal_connect(record, "notify::active", G_CALLBACK(+[](GtkSwitch* control, GParamSpec*, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            if (!self->updating) self->Record(gtk_switch_get_active(control));
        }), this);
        status = Class(Label(""), "lexicon-muted");
        capture = Button(tx::kCaptureNow, [this] { Capture(); });
        for (auto* item : {dictionaries, record, Label(tx::kRecordDaily)}) Add(header, item);
        gtk_box_pack_end(GTK_BOX(header), capture, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(header), status, FALSE, FALSE, 0);
        Add(root, header);

        auto* content = Row(12);
        section_list = Named(gtk_tree_view_new_with_model(GTK_TREE_MODEL(section_rows)), "日期");
        gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(section_list), FALSE);
        gtk_tree_view_set_enable_search(GTK_TREE_VIEW(section_list), FALSE);
        auto* renderer = gtk_cell_renderer_text_new();
        g_object_set(renderer, "height", 40, "xpad", 8, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
        gtk_tree_view_append_column(GTK_TREE_VIEW(section_list), gtk_tree_view_column_new_with_attributes("", renderer, "markup", 0, nullptr));
        g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(section_list)), "changed", G_CALLBACK(+[](GtkTreeSelection*, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            if (!self->updating) self->ShowSection();
        }), this);
        auto* left = Table(section_list);
        gtk_widget_set_size_request(left, 200, -1);
        Add(content, left);

        auto *right = Column(8), *toolbar = Row(8), *segments = Row(0);
        for (const auto item : {lx::Filter::Everything, lx::Filter::UsedOnce, lx::Filter::LongPhrases, lx::Filter::Unscored, lx::Filter::Flagged}) {
            filters.push_back(Button(tx::FilterTitle(item), [this, item] { filter = item; ShowWords(); }, "segment"));
            Add(segments, filters.back());
        }
        gtk_widget_set_valign(segments, GTK_ALIGN_CENTER);
        Add(toolbar, segments);
        count = Class(Label(""), "lexicon-muted");
        score = Button(tx::kScore, [this] { Score(); });
        delete_highest = Button(tx::kDeleteHighest, [this] { if (const auto* section = Selected()) Delete(lx::HighestScored(*section, visible), true); });
        remove = Button(tx::kDelete, [this] { DeleteSelected(); });
        undo = Button(tx::kUndo, [this] { Undo(); });
        for (auto* item : {undo, remove, delete_highest, score, count}) gtk_box_pack_end(GTK_BOX(toolbar), item, FALSE, FALSE, 0);
        Add(right, toolbar);
        words = Named(gtk_tree_view_new_with_model(GTK_TREE_MODEL(word_rows)), "学习词");
        gtk_tree_view_set_enable_search(GTK_TREE_VIEW(words), FALSE);
        gtk_tree_selection_set_mode(gtk_tree_view_get_selection(GTK_TREE_VIEW(words)), GTK_SELECTION_MULTIPLE);
        AddColumn(lx::Column::Word, 200, kWord, kWordColor);
        AddColumn(lx::Column::Code, 190, kCode, kWordColor);
        AddColumn(lx::Column::Count, 60, kCount, kWordColor);
        AddColumn(lx::Column::Score, 56, kScoreText, kScoreColor);
        AddColumn(lx::Column::Change, 100, kChange, kChangeColor);
        gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(words), TRUE);
        g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(words)), "changed", G_CALLBACK(+[](GtkTreeSelection*, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            if (!self->updating) self->ShowActions();
        }), this);
        g_signal_connect(words, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer data) -> gboolean {
            if (event->keyval != GDK_KEY_Delete && event->keyval != GDK_KEY_KP_Delete && event->keyval != GDK_KEY_BackSpace) return FALSE;
            static_cast<Impl*>(data)->DeleteSelected();
            return TRUE;
        }), this);
        empty = Class(Label(""), "lexicon-muted");
        gtk_label_set_line_wrap(GTK_LABEL(empty), TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(empty), PANGO_ELLIPSIZE_NONE);
        gtk_label_set_justify(GTK_LABEL(empty), GTK_JUSTIFY_CENTER);
        gtk_label_set_max_width_chars(GTK_LABEL(empty), 40);
        gtk_widget_set_halign(empty, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(empty, GTK_ALIGN_CENTER);
        Add(right, Table(words, empty), true);
        footer = Label("", "caption");
        Add(right, footer);
        Add(content, right, true);
        Add(root, content, true);
        gtk_widget_show_all(root);
        for (auto* item : {undo, delete_highest, score}) gtk_widget_hide(item);
    }
    void SortBy(lx::Column kind) {
        sort = lx::Sort{kind, !(sort && sort->column == kind && sort->ascending)};
        ShowWords();
    }
    void AddColumn(lx::Column kind, int width, int text, int color) {
        auto* renderer = gtk_cell_renderer_text_new();
        g_object_set(renderer, "height", 22, "xpad", 6, "ypad", 0, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
        auto* column = gtk_tree_view_column_new_with_attributes(tx::ColumnTitle(kind), renderer, "text", text, "foreground", color,
                                                                "cell-background", kBackground, nullptr);
        gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_FIXED);
        gtk_tree_view_column_set_fixed_width(column, width);
        gtk_tree_view_column_set_min_width(column, 50);
        gtk_tree_view_column_set_resizable(column, TRUE);
        gtk_tree_view_column_set_expand(column, kind == lx::Column::Change);
        gtk_tree_view_column_set_clickable(column, TRUE);
        if (kind == lx::Column::Score) gtk_widget_set_tooltip_text(gtk_tree_view_column_get_button(column), branding::kAIGenerated);
        g_object_set_data(G_OBJECT(column), "kind", GINT_TO_POINTER(static_cast<int>(kind)));
        g_signal_connect(column, "clicked", G_CALLBACK(+[](GtkTreeViewColumn* column, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            const auto kind = static_cast<lx::Column>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(column), "kind")));
            self->SortBy(kind);
        }), this);
        gtk_tree_view_append_column(GTK_TREE_VIEW(words), column);
        columns.push_back(column);
    }
    void Style() {
        const auto color = [&](const char* name) { return host.preferences.Color(name); };
        const auto rules = ".lexicon-review { background: " + color("surface") + "; padding: 14px; }"
            ".lexicon-review label { font-size: 12px; } .lexicon-review label.lexicon-muted { font-size: 11px; color: " + color("textMuted") + "; }"
            ".lexicon-review button label { font-size: 11px; } .lexicon-review label.caption { font-size: 10px; }"
            ".lexicon-table { background: " + color("surfaceSecondary") + "; border-radius: 8px; }"
            ".lexicon-table treeview { background: " + color("surfaceSecondary") + "; color: " + color("textPrimary") + "; font-size: 12px; }"
            ".lexicon-table treeview:selected { background: mix(" + color("surfaceSecondary") + ", " + color("accentGreen") + ", 0.28); color: " + color("textPrimary") + "; }"
            ".lexicon-table header button { background: " + color("surfaceSecondary") + "; border-radius: 0; border-bottom: 1px solid " + color("border") + "; padding: 2px 6px; }"
            ".lexicon-table header button label { color: " + color("textSecondary") + "; }";
        gtk_css_provider_load_from_data(css, rules.c_str(), -1, nullptr);
        gtk_widget_set_tooltip_text(score, ("把未评分的学习词发送给 " + host.connector().service.name + "，按 1–5 分标出疑似误学的词").c_str());
    }
    void Choose(const lx::Lexicon& next) {
        if (!round && &next != lexicon) {
            lexicon = &next;
            notice.clear();
        }
        Refresh();
    }
    void Record(bool daily) {
        try { host.preferences.Set("recordsDaily", daily); }
        catch (const std::exception&) {
            Refresh();
            return host.alert(GTK_WINDOW(window), tx::kCaptureFailed, "设置没有保存，请检查数据文件夹的权限。");
        }
        // Without a dictionary there is nothing to compare yet.
        if (daily && storage.HasDictionary(lexicon->dictionary)) Capture();
        else Refresh();
    }
};

LexiconReview::LexiconReview(LexiconHost& host) : impl_(std::make_unique<Impl>(host)) {}
LexiconReview::~LexiconReview() = default;
GtkWidget* LexiconReview::Window() const { return impl_->window; }
void LexiconReview::Refresh() {
    impl_->Style();
    if (impl_->round && !impl_->host.preferences.Scoring().enabled) { // the consent was taken back
        impl_->round->Cancel();
        return impl_->EndScoring();
    }
    impl_->Refresh();
}
void LexiconReview::Show(const std::string& dictionary) {
    impl_->Style();
    if (const auto* lexicon = lx::FindLexicon(dictionary)) impl_->Choose(*lexicon);
    gtk_widget_show(impl_->window);
    if (!impl_->host.rendering) gtk_window_present(GTK_WINDOW(impl_->window));
}
} // namespace rimes::desktop
