#include "session.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <thread>

namespace {

namespace fs = std::filesystem;
namespace audio = cy::audio;
namespace ui = audio::ui;
namespace app = audio::desktop;

std::string path_text(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

fs::path make_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string tr(const char* message) { return cyui::tr((std::string("CyAudioLab.App.") + message).c_str(), message); }
std::string label(const char* message) { return cyui::trLabel((std::string("CyAudioLab.App.") + message).c_str(), message); }

void translations() {
    ui::register_translations();
    const std::pair<const char*, const char*> french[]{
        {"Workbench", "Investigation"}, {"Options", "Options"}, {"Diagnostics", "Diagnostics"},
        {"Language", "Langue"}, {"Theme", "Thème"}, {"Text size", "Taille du texte"}, {"Licenses", "Licences"},
        {"Analysis inputs", "Entrées des analyses"}, {"Second recording", "Second enregistrement"},
        {"ENF reference", "Référence ENF"}, {"C2PA sidecar", "Manifeste C2PA joint"}, {"Clear", "Effacer"},
        {"Models", "Modèles"}, {"Local model verified", "Modèle local vérifié"},
        {"Local model absent", "Modèle local absent"}, {"Shared model verified", "Modèle partagé vérifié"},
        {"Shared model not ready", "Modèle partagé indisponible"},
        {"CyModelHub unavailable", "CyModelHub inaccessible"}, {"Checking model catalog", "Consultation du catalogue"},
        {"Refresh models", "Actualiser les modèles"}, {"Download model", "Télécharger le modèle"},
        {"Import model file", "Importer un fichier modèle"}, {"Use shared model", "Utiliser le modèle partagé"},
        {"Install the model in Options.", "Installez le modèle dans Options."},
        {"Stop listening", "Arrêter l’écoute"}, {"Copy log", "Copier le journal"}, {"No events yet.", "Aucun événement."},
        {"Open audio file", "Ouvrir un fichier audio"}, {"Open case", "Ouvrir un dossier"},
        {"Save case", "Enregistrer le dossier"}, {"Export HTML", "Exporter le HTML"}, {"Export JSON", "Exporter le JSON"},
        {"Open audio files", "Fichiers audio"}, {"JSON files", "Fichiers JSON"}, {"HTML files", "Fichiers HTML"},
        {"All files", "Tous les fichiers"}, {"Case changed", "Dossier modifié"},
        {"Save or discard changes to the current case before continuing.", "Enregistrez ou abandonnez les changements du dossier en cours."},
        {"Save and continue", "Enregistrer et continuer"}, {"Discard changes", "Abandonner les changements"}, {"Cancel", "Annuler"},
        {"Completed", "Terminé"}, {"Cancelled", "Annulé"}, {"Task in progress", "Traitement en cours"},
        {"An audio output is unavailable.", "Aucune sortie audio disponible."},
        {"ONNX Runtime is unavailable in this build.", "ONNX Runtime est indisponible dans cette compilation."},
        {"Engine and application", "Moteur et application"}, {"Model", "Modèle"},
    };
    cyui::TranslationCatalog catalog;
    for (const auto& [english, translation] : french) catalog.emplace(std::string("CyAudioLab.App.") + english, translation);
    cyui::registerTranslations("fr", catalog);
}

struct Preferences {
    std::string language{"en"};
    std::string theme{"amber-night"};
    float font_scale{1};
};

constexpr std::array themes{"amber-night", "mid-grey", "light-grey", "violet", "navy"};

Preferences read_preferences(const fs::path& file) {
    std::ifstream input(file);
    if (!input) return {};
    try {
        const auto json = nlohmann::json::parse(input);
        if (json.at("version") != 1) return {};
        Preferences result;
        const auto language = json.value("language", result.language);
        if (language == "en" || language == "fr") result.language = language;
        const auto theme = json.value("theme", result.theme);
        if (std::ranges::find(themes, theme) != themes.end()) result.theme = theme;
        result.font_scale = std::clamp(json.value("fontScale", 1.F), .8F, 1.6F);
        return result;
    } catch (const nlohmann::json::exception&) {
        return {};
    }
}

void write_preferences(const fs::path& file, const Preferences& preferences) {
    std::ofstream output(file);
    output << nlohmann::json{{"version", 1}, {"language", preferences.language},
        {"theme", preferences.theme}, {"fontScale", preferences.font_scale}}.dump(2);
    output.close();
    if (!output) throw audio::Error(audio::ErrorCode::io, "Cannot save preferences");
}

void apply(const Preferences& preferences, float dpi) {
    cyui::Config style;
    style.themeKey = preferences.theme.c_str();
    style.density = cyui::Density::compact;
    style.dpiScale = dpi;
    cyui::apply(style);
    cyui::setLocale(preferences.language.c_str());
    ImGui::GetStyle().FontScaleMain = preferences.font_scale;
}

struct WorkResult {
    std::shared_ptr<const app::Session> session;
    std::optional<app::Playback> playback;
    std::optional<app::Catalog> catalog;
    std::string error;
    bool cancelled{};
};

class Jobs {
public:
    bool busy() const { return thread_.joinable(); }

    void start(auto work) {
        if (busy()) return;
        progress_.reset();
        thread_ = std::jthread([this, work = std::move(work)](std::stop_token stop) mutable {
            WorkResult result;
            try {
                result = audio::with_operation_control({stop, [&](const auto& event) {
                    std::lock_guard lock(mutex_);
                    progress_ = ui::Progress::snapshot(event);
                }}, [&] { return work(); });
            } catch (const audio::Error& error) {
                if (error.code() == audio::ErrorCode::cancelled) result.cancelled = true;
                else result.error = error.what();
            } catch (const std::exception& error) {
                result.error = error.what();
            }
            std::lock_guard lock(mutex_);
            result_ = std::move(result);
        });
    }

    std::optional<ui::Progress> progress() {
        std::lock_guard lock(mutex_);
        return progress_;
    }

    std::optional<WorkResult> poll() {
        std::optional<WorkResult> result;
        {
            std::lock_guard lock(mutex_);
            if (!result_) return {};
            result.swap(result_);
        }
        thread_.join();
        return result;
    }

    void cancel() { thread_.request_stop(); }

private:
    std::mutex mutex_;
    std::optional<ui::Progress> progress_;
    std::optional<WorkResult> result_;
    std::jthread thread_;
};

enum class Dialog { audio, open_case, save_case, html, json, comparison, enf, c2pa, model };
struct DialogResult { Dialog kind; fs::path file; std::string error; };
struct DialogMailbox {
    std::mutex mutex;
    std::optional<DialogResult> result;
    bool pending{};
};
struct DialogRequest { std::shared_ptr<DialogMailbox> mailbox; Dialog kind; };

void SDLCALL dialog_callback(void* userdata, const char* const* files, int) {
    std::unique_ptr<DialogRequest> request(static_cast<DialogRequest*>(userdata));
    std::lock_guard lock(request->mailbox->mutex);
    DialogResult result{request->kind};
    if (!files) result.error = SDL_GetError();
    else if (*files) result.file = make_path(*files);
    request->mailbox->result = std::move(result);
    request->mailbox->pending = false;
}

class Player {
public:
    void stop() {
        stream_.reset();
        playback_.reset();
        fed_ = 0;
    }

    void play(app::Playback playback) {
        stop();
        if (playback.audio.interleaved.empty()) return;
        const SDL_AudioSpec input{SDL_AUDIO_F32, 1, playback.audio.sample_rate};
        stream_.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &input, nullptr, nullptr));
        if (!stream_) throw audio::Error(audio::ErrorCode::io, SDL_GetError());
        playback_ = std::move(playback);
        feed();
        if (!SDL_ResumeAudioStreamDevice(stream_.get())) throw audio::Error(audio::ErrorCode::io, SDL_GetError());
    }

    std::optional<std::uint64_t> update() {
        if (!playback_) return {};
        const auto queued = SDL_GetAudioStreamQueued(stream_.get());
        if (queued < 0) {
            stop();
            return {};
        }
        if (queued == 0 && fed_ == playback_->audio.interleaved.size()) {
            const auto last = playback_->begin + fed_;
            stop();
            return last;
        }
        const auto position = playback_->begin + fed_ - std::min<std::size_t>(fed_, static_cast<std::size_t>(queued) / sizeof(float));
        if (queued < playback_->audio.sample_rate * static_cast<int>(sizeof(float)) / 4) feed();
        return position;
    }

    bool playing() const { return playback_.has_value(); }

private:
    void feed() {
        const auto& audio = playback_->audio;
        const auto count = std::min(audio.interleaved.size() - fed_, static_cast<std::size_t>(audio.sample_rate / 2));
        if (!count) return;
        if (!SDL_PutAudioStreamData(stream_.get(), audio.interleaved.data() + fed_, static_cast<int>(count * sizeof(float)))) {
            throw cy::audio::Error(cy::audio::ErrorCode::io, SDL_GetError());
        }
        fed_ += count;
        if (fed_ == audio.interleaved.size()) SDL_FlushAudioStream(stream_.get());
    }

    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream_{nullptr, SDL_DestroyAudioStream};
    std::optional<app::Playback> playback_;
    std::size_t fed_{};
};

class Application {
public:
    Application(SDL_Window* window, fs::path data, Preferences preferences, bool audio_output)
        : window_(window), data_(std::move(data)), preferences_(std::move(preferences)),
          models_(data_ / "models"), session_(std::make_shared<app::Session>(app::empty_session(data_))), audio_output_(audio_output) {
        refresh_models();
    }

    void open(const fs::path& path) {
        if (path.extension() != ".json") {
            run([path](auto& session) { app::open_audio(session, path); });
        } else if (session_->dirty) {
            next_case_ = path;
            confirmation_ = Confirmation::open_case;
        } else {
            run([path](auto& session) { app::open_case(session, path); });
        }
    }

    bool ready() const { return !jobs_.busy(); }
    bool closing() const { return close_; }
    const app::Session& session() const { return *session_; }
    const std::string& error() const { return error_; }
    void smoke_measure() {
        const auto request = ui::AnalysisRequest{ui::Tool::welch, session_->stream, {}, {}, {1024, 512, audio::Window::hann,
            audio::SpectralScale::power_density}, {}};
        handle(request);
    }
    void smoke_replay() { handle(ui::FileAction::replay_case); }
    void smoke_listen() {
        ui::AnalysisRequest selection;
        selection.stream_index = session_->stream;
        selection.frames = audio::FrameRange{0, std::min<std::uint64_t>(session_->frames.value_or(4096), 4096)};
        handle(ui::Audition{selection});
    }
    bool observed_playback() const { return playhead_.value_or(0) > 0; }

    void exit() {
        if (jobs_.busy()) {
            jobs_.cancel();
            closing_after_job_ = true;
        } else if (session_->dirty) confirmation_ = Confirmation::exit_app;
        else close_ = true;
    }

    void update() {
        if (auto result = jobs_.poll()) {
            if (!result->error.empty()) {
                continuation_.reset();
                fail(std::move(result->error));
            }
            else if (result->cancelled) {
                continuation_.reset();
                append_log(tr("Cancelled"));
                cyui::notify(tr("Cancelled").c_str());
            } else {
                if (result->session) {
                    if (session_->revision != result->session->revision) {
                        player_.stop();
                        playhead_.reset();
                    }
                    session_ = std::move(result->session);
                }
                if (result->catalog) catalog_ = std::move(*result->catalog);
                if (result->playback) {
                    try { player_.play(std::move(*result->playback)); }
                    catch (const std::exception& error) { player_.stop(); fail(error.what()); }
                }
                append_log(tr("Completed"));
                if (result->session) cyui::notify(tr("Completed").c_str(), cyui::Tone::success);
                if (continuation_) {
                    const auto action = *continuation_;
                    continuation_.reset();
                    continue_to(action);
                }
            }
            if (closing_after_job_) {
                closing_after_job_ = false;
                exit();
            }
        }
        std::optional<DialogResult> dialog;
        {
            std::lock_guard lock(mailbox_->mutex);
            dialog.swap(mailbox_->result);
        }
        if (dialog) accept(*dialog);
        try {
            if (auto frame = player_.update()) playhead_ = frame;
        } catch (const std::exception& error) {
            player_.stop();
            fail(error.what());
        }
    }

    void draw(float dpi) {
        if (ImGui::BeginTabBar("##desktop")) {
            if (ImGui::BeginTabItem(label("Workbench").c_str())) {
                if (player_.playing() && cyui::button(label("Stop listening").c_str())) player_.stop();
                const auto progress = jobs_.progress();
                const auto available_tools = tools();
                const auto* source = session_->source();
                const auto* document = source || !session_->manifest.empty() ? &session_->document : nullptr;
                const auto data = ui::WorkbenchData{session_->revision, source, session_->stream, session_->frames,
                    playhead_, session_->signal.get(), document, session_->replay.get(), jobs_.busy(),
                    progress ? &*progress : nullptr, error_, available_tools, audio_output_};
                for (auto&& request : ui::draw_workbench("workbench", workbench_, data)) {
                    std::visit([&](auto&& action) { handle(std::move(action)); }, request);
                }
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(label("Options").c_str())) {
                options(dpi);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(label("Diagnostics").c_str())) {
                if (cyui::button(label("Copy log").c_str())) ImGui::SetClipboardText(log_.c_str());
                if (log_.empty()) cyui::textDim("%s", tr("No events yet.").c_str());
                else ImGui::InputTextMultiline("##diagnostics", log_.data(), log_.size() + 1,
                    cyui::dp(-1, 380), ImGuiInputTextFlags_ReadOnly);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        draw_confirmation();
    }

    void fail(std::string error) {
        error_ = std::move(error);
        append_log(error_);
    }

private:
    enum class Confirmation { exit_app, open_case };
    SDL_Window* window_;
    fs::path data_;
    Preferences preferences_;
    audio::ModelStore models_;
    std::shared_ptr<const app::Session> session_;
    bool audio_output_;
    ui::WorkbenchState workbench_;
    app::AnalysisInputs inputs_;
    app::Catalog catalog_;
    std::optional<std::uint64_t> playhead_;
    Player player_;
    std::string error_;
    std::string log_;
    std::shared_ptr<DialogMailbox> mailbox_{std::make_shared<DialogMailbox>()};
    std::optional<Confirmation> confirmation_;
    std::optional<Confirmation> continuation_;
    fs::path next_case_;
    std::optional<ui::AnalysisRequest> pending_analysis_;
    bool close_{};
    bool closing_after_job_{};
    Jobs jobs_;

    std::vector<ui::Tool> tools() const {
        std::vector<ui::Tool> result;
        for (const auto tool : ui::default_tools) {
            if (tool == ui::Tool::synthetic_speech && !audio::onnx_available()) continue;
            if (tool == ui::Tool::c2pa && !audio::c2pa_available()) continue;
            result.push_back(tool);
        }
        return result;
    }

    void append_log(const std::string& line) {
        log_ += line + '\n';
        if (log_.size() > 128 * 1024) log_.erase(0, log_.find('\n', log_.size() / 2) + 1);
        std::ofstream output(data_ / "logs" / "desktop.log", std::ios::app);
        output << line << '\n';
    }

    void run(auto action) {
        if (jobs_.busy()) return;
        error_.clear();
        jobs_.start([original = session_, action = std::move(action)]() mutable {
            auto copy = std::make_shared<app::Session>(*original);
            action(*copy);
            WorkResult result;
            result.session = std::move(copy);
            return result;
        });
    }

    void refresh_models() {
        jobs_.start([models = models_] {
            WorkResult result;
            result.catalog = app::inspect_models(models);
            return result;
        });
    }

    void import_model(fs::path file = {}) {
        if (jobs_.busy()) return;
        error_.clear();
        jobs_.start([models = models_, file = std::move(file)] {
            const auto& descriptor = audio::speech_detector_model();
            if (file.empty()) static_cast<void>(models.download(descriptor));
            else static_cast<void>(models.install(descriptor, file));
            WorkResult result;
            result.catalog = app::inspect_models(models);
            return result;
        });
    }

    void choose(Dialog kind) {
        if (jobs_.busy()) return;
        {
            std::lock_guard lock(mailbox_->mutex);
            if (mailbox_->pending) return;
            mailbox_->pending = true;
        }
        static constexpr SDL_DialogFileFilter audio_filters[]{{"Audio", "wav;flac;mp3;m4a;ogg;opus;aac;mp4;mov;mkv;wma;aiff;caf"}, {"*", "*"}};
        static constexpr SDL_DialogFileFilter json[]{{"JSON", "json"}};
        static constexpr SDL_DialogFileFilter html[]{{"HTML", "html"}};
        static constexpr SDL_DialogFileFilter c2pa[]{{"C2PA", "c2pa"}};
        static constexpr SDL_DialogFileFilter onnx[]{{"ONNX", "onnx;bin"}};
        std::span<const SDL_DialogFileFilter> filters = json;
        if (kind == Dialog::audio || kind == Dialog::comparison) filters = audio_filters;
        else if (kind == Dialog::html) filters = html;
        else if (kind == Dialog::c2pa) filters = c2pa;
        else if (kind == Dialog::model) filters = onnx;
        auto request = std::make_unique<DialogRequest>(DialogRequest{mailbox_, kind});
        if (kind == Dialog::save_case || kind == Dialog::html || kind == Dialog::json) {
            SDL_ShowSaveFileDialog(dialog_callback, request.release(), window_, filters.data(), static_cast<int>(filters.size()), nullptr);
        } else {
            SDL_ShowOpenFileDialog(dialog_callback, request.release(), window_, filters.data(), static_cast<int>(filters.size()), nullptr, false);
        }
    }

    void accept(DialogResult& dialog) {
        if (!dialog.error.empty()) fail(std::move(dialog.error));
        if (dialog.file.empty()) {
            pending_analysis_.reset();
            continuation_.reset();
            next_case_.clear();
            return;
        }
        if (dialog.file.extension().empty()) {
            if (dialog.kind == Dialog::html) dialog.file += ".html";
            if (dialog.kind == Dialog::save_case || dialog.kind == Dialog::json) dialog.file += ".json";
        }
        switch (dialog.kind) {
        case Dialog::audio: run([file = dialog.file](auto& session) { app::open_audio(session, file); }); break;
        case Dialog::open_case: run([file = dialog.file](auto& session) { app::open_case(session, file); }); break;
        case Dialog::save_case: run([file = dialog.file](auto& session) { app::save_project(session, file); }); break;
        case Dialog::html: run([file = dialog.file](auto& session) { app::export_html(session, file); }); break;
        case Dialog::json: run([file = dialog.file](auto& session) { app::export_json(session, file); }); break;
        case Dialog::comparison: inputs_.comparison = dialog.file; break;
        case Dialog::enf: inputs_.enf_reference = dialog.file; break;
        case Dialog::c2pa: inputs_.c2pa_sidecar = dialog.file; break;
        case Dialog::model: import_model(dialog.file); break;
        }
        if (pending_analysis_) {
            const auto request = *pending_analysis_;
            pending_analysis_.reset();
            handle(request);
        }
    }

    void save() {
        if (session_->manifest.empty()) choose(Dialog::save_case);
        else run([](auto& session) { app::save_project(session, session.manifest); });
    }

    void handle(ui::FileAction action) {
        switch (action) {
        case ui::FileAction::open_audio: choose(Dialog::audio); break;
        case ui::FileAction::open_case:
            next_case_.clear();
            if (!jobs_.busy() && session_->dirty) confirmation_ = Confirmation::open_case;
            else choose(Dialog::open_case);
            break;
        case ui::FileAction::save_case: save(); break;
        case ui::FileAction::replay_case:
            run([models = models_](auto& session) {
                session.replay = std::make_shared<audio::CaseReplayReport>(audio::replay_case(session.document, session.directory, &models));
            });
            break;
        case ui::FileAction::export_html: choose(Dialog::html); break;
        case ui::FileAction::export_json: choose(Dialog::json); break;
        case ui::FileAction::cancel_task: jobs_.cancel(); break;
        }
    }

    void handle(const ui::SelectSource& request) {
        const auto& sources = session_->document.sources;
        const auto found = std::ranges::find(sources, request.sha256, &audio::SourceFile::sha256);
        if (found != sources.end()) {
            run([index = static_cast<std::size_t>(found - sources.begin())](auto& session) { app::select_source(session, index); });
        }
    }

    void handle(ui::SelectStream request) {
        if (session_->active) run([request](auto& session) { app::select_source(session, *session.active, request.stream_index); });
    }

    void handle(ui::Seek request) {
        if (request.stream_index != session_->stream) return;
        player_.stop();
        playhead_ = request.frame;
    }

    void handle(ui::Audition request) {
        if (!audio_output_ || jobs_.busy()) return;
        player_.stop();
        error_.clear();
        jobs_.start([session = session_, selection = std::move(request.selection), start = playhead_] {
            WorkResult result;
            result.playback = app::audition(*session, selection, start);
            return result;
        });
    }

    void handle(ui::SaveAnnotation request) {
        run([annotation = std::move(request.value)](auto& session) mutable { app::save_annotation(session, std::move(annotation)); });
    }

    void handle(ui::AnalysisRequest request) {
        if (jobs_.busy()) return;
        if (request.tool == ui::Tool::comparison && inputs_.comparison.empty()) {
            pending_analysis_ = request;
            choose(Dialog::comparison);
        } else if (request.tool == ui::Tool::enf && inputs_.enf_reference.empty()) {
            pending_analysis_ = request;
            choose(Dialog::enf);
        } else if (request.tool == ui::Tool::synthetic_speech && !catalog_.local) {
            fail(tr("Install the model in Options."));
        } else {
            run([request, inputs = inputs_, models = models_](auto& session) { app::analyze(session, request, inputs, models); });
        }
    }

    void continue_to(Confirmation action) {
        if (action == Confirmation::exit_app) close_ = true;
        else if (!next_case_.empty()) {
            auto path = std::move(next_case_);
            next_case_.clear();
            run([path = std::move(path)](auto& session) { app::open_case(session, path); });
        }
        else choose(Dialog::open_case);
    }

    void draw_confirmation() {
        if (!confirmation_) return;
        const auto title = label("Case changed");
        if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
        if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted(tr("Save or discard changes to the current case before continuing.").c_str());
        if (cyui::primaryButton(label("Save and continue").c_str())) {
            continuation_ = confirmation_;
            confirmation_.reset();
            ImGui::CloseCurrentPopup();
            save();
        }
        ImGui::SameLine();
        if (cyui::button(label("Discard changes").c_str())) {
            const auto action = *confirmation_;
            confirmation_.reset();
            ImGui::CloseCurrentPopup();
            continue_to(action);
        }
        ImGui::SameLine();
        if (cyui::button(label("Cancel").c_str())) {
            confirmation_.reset();
            next_case_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void input(const char* name, Dialog kind, fs::path& file) {
        cyui::property(tr(name).c_str());
        const auto shown = file.empty() ? tr(name) : path_text(file.filename());
        if (cyui::button((shown + "###file").c_str())) choose(kind);
        if (!file.empty()) {
            cyui::tooltip(path_text(file).c_str());
            ImGui::SameLine();
            if (cyui::button(label("Clear").c_str())) file.clear();
        }
    }

    void options(float dpi) {
        bool modified = false;
        if (cyui::beginProperties("##appearance")) {
            cyui::property(tr("Language").c_str());
            if (ImGui::BeginCombo("##locale", preferences_.language == "fr" ? "Français" : "English")) {
                if (ImGui::Selectable("English", preferences_.language == "en")) { preferences_.language = "en"; modified = true; }
                if (ImGui::Selectable("Français", preferences_.language == "fr")) { preferences_.language = "fr"; modified = true; }
                ImGui::EndCombo();
            }
            cyui::property(tr("Theme").c_str());
            if (ImGui::BeginCombo("##theme", preferences_.theme.c_str())) {
                for (const auto* theme : themes) {
                    if (ImGui::Selectable(theme, preferences_.theme == theme)) { preferences_.theme = theme; modified = true; }
                }
                ImGui::EndCombo();
            }
            cyui::property(tr("Text size").c_str());
            modified |= ImGui::SliderFloat("##font-size", &preferences_.font_scale, .8F, 1.6F, "%.2fx");
            cyui::endProperties();
        }
        if (modified) {
            apply(preferences_, dpi);
            try { write_preferences(data_ / "settings" / "ui-preferences.json", preferences_); }
            catch (const std::exception& error) { fail(error.what()); }
        }
        cyui::sectionTitle(tr("Analysis inputs").c_str());
        {
            const cyui::ScopedDisabled disabled(jobs_.busy());
            if (cyui::beginProperties("##analysis-inputs")) {
                { const cyui::ScopedID id("comparison"); input("Second recording", Dialog::comparison, inputs_.comparison); }
                { const cyui::ScopedID id("enf"); input("ENF reference", Dialog::enf, inputs_.enf_reference); }
                { const cyui::ScopedID id("sidecar"); input("C2PA sidecar", Dialog::c2pa, inputs_.c2pa_sidecar); }
                cyui::endProperties();
            }
        }
        cyui::sectionTitle(tr("Models").c_str());
        const auto& descriptor = audio::speech_detector_model();
        cyui::textDim("%s   ·   %s   ·   %.2f MiB", descriptor.id.c_str(), descriptor.license.c_str(),
            static_cast<double>(descriptor.byte_size) / 1048576);
        cyui::textDim("%s", tr(catalog_.local ? "Local model verified" : "Local model absent").c_str());
        constexpr std::array hub_status{"Checking model catalog", "Shared model not ready", "Shared model verified", "CyModelHub unavailable"};
        cyui::textDim("%s", tr(hub_status[static_cast<std::size_t>(catalog_.hub)]).c_str());
        if (!catalog_.detail.empty()) cyui::tooltip(catalog_.detail.c_str());
        if (!audio::onnx_available()) cyui::textDim("%s", tr("ONNX Runtime is unavailable in this build.").c_str());
        {
            const cyui::ScopedDisabled disabled(jobs_.busy() || !audio::onnx_available());
            if (cyui::button(label("Refresh models").c_str())) refresh_models();
            ImGui::SameLine();
            if (cyui::button(label("Import model file").c_str())) choose(Dialog::model);
            if (!catalog_.local) {
                ImGui::SameLine();
                if (cyui::button(label("Download model").c_str())) import_model();
                if (catalog_.hub == app::HubState::ready) {
                    ImGui::SameLine();
                    if (cyui::button(label("Use shared model").c_str())) import_model(catalog_.shared_file);
                }
            }
        }
        if (jobs_.busy()) {
            if (auto progress = jobs_.progress()) {
                const auto ratio = progress->total && *progress->total ? static_cast<float>(
                    static_cast<double>(progress->completed) / static_cast<double>(*progress->total)) : -1.F;
                cyui::progressBar(std::clamp(ratio, -1.F, 1.F), cyui::dp(-1, 0), tr("Task in progress").c_str());
            }
            if (cyui::button(label("Cancel").c_str())) jobs_.cancel();
        }
        if (!error_.empty()) cyui::callout(cyui::Tone::error, error_.c_str());
        cyui::sectionTitle(tr("Licenses").c_str());
        cyui::textDim("%s · MIT   |   CyToolsCore · MIT   |   CyUI · MIT   |   Dear ImGui · MIT", tr("Engine and application").c_str());
        cyui::textDim("SDL · zlib   |   FFmpeg · SDK   |   %s AASIST · %s", tr("Model").c_str(), descriptor.license.c_str());
    }
};

struct DesktopArgs {
    fs::path data;
    fs::path input;
    fs::path capture;
    bool smoke{};
};

DesktopArgs parse_arguments(int argc, char** argv) {
    DesktopArgs args;
    for (int i = 1; i < argc; ++i) {
        const std::string_view token(argv[i]);
        if (token == "--data-dir" && i + 1 < argc) args.data = make_path(argv[++i]);
        else if (token == "--capture" && i + 1 < argc) args.capture = make_path(argv[++i]);
        else if (token == "--smoke-test") args.smoke = true;
        else if (token.starts_with("-") || !args.input.empty()) throw std::runtime_error("Invalid command line");
        else args.input = make_path(token);
    }
    return args;
}

int desktop(DesktopArgs args) {
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    struct SDLGuard { ~SDLGuard() { SDL_Quit(); } } sdl;
    const bool audio_output = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (args.data.empty()) {
        std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("CyLabs", "CyAudioLab"), SDL_free);
        if (!pref) throw std::runtime_error(SDL_GetError());
        args.data = make_path(pref.get());
    }
    fs::create_directories(args.data / "settings");
    fs::create_directories(args.data / "logs");
    const auto flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (args.smoke ? SDL_WINDOW_HIDDEN : 0);
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(SDL_CreateWindow("CyAudioLab", 1300, 860, flags), SDL_DestroyWindow);
    if (!window) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateRenderer(window.get(), args.smoke ? "software" : nullptr), SDL_DestroyRenderer);
    if (!renderer) throw std::runtime_error(SDL_GetError());
    SDL_SetRenderVSync(renderer.get(), 1);
    IMGUI_CHECKVERSION();
    auto* imgui = ImGui::CreateContext();
    struct ImGuiGuard {
        ImGuiContext* context;
        bool platform{}, renderer{};
        ~ImGuiGuard() {
            if (renderer) ImGui_ImplSDLRenderer3_Shutdown();
            if (platform) ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext(context);
        }
    } gui{imgui};
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto preferences = read_preferences(args.data / "settings" / "ui-preferences.json");
    auto dpi = SDL_GetWindowDisplayScale(window.get());
    if (dpi <= 0) dpi = 1;
    translations();
    apply(preferences, dpi);
    cyui::loadFonts();
    gui.platform = ImGui_ImplSDL3_InitForSDLRenderer(window.get(), renderer.get());
    if (!gui.platform) throw std::runtime_error("Cannot initialize ImGui SDL3 platform");
    gui.renderer = ImGui_ImplSDLRenderer3_Init(renderer.get());
    if (!gui.renderer) throw std::runtime_error("Cannot initialize ImGui SDL3 renderer");
    Application app(window.get(), fs::absolute(args.data), preferences, audio_output);

    int smoke_phase = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
    while (!app.closing()) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) app.exit();
            if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                dpi = std::max(1.F, SDL_GetWindowDisplayScale(window.get()));
                const auto font_scale = ImGui::GetStyle().FontScaleMain;
                cyui::applyDpi(dpi);
                ImGui::GetStyle().FontScaleMain = font_scale;
            }
            if (event.type == SDL_EVENT_DROP_FILE && app.ready()) app.open(make_path(event.drop.data));
        }
        app.update();
        if (!args.input.empty() && app.ready()) {
            app.open(args.input);
            args.input.clear();
        }
        bool smoke_complete = false;
        if (args.smoke && app.ready()) {
            if (!app.error().empty()) throw std::runtime_error(app.error());
            if (smoke_phase == 0 && app.session().signal) { app.smoke_measure(); ++smoke_phase; }
            else if (smoke_phase == 1 && !app.session().document.analyses.empty()) { app.smoke_replay(); ++smoke_phase; }
            else if (smoke_phase == 2 && app.session().replay) {
                if (!app.session().replay->matches_recorded) throw std::runtime_error("Desktop replay did not match");
                app.smoke_listen();
                ++smoke_phase;
            } else if (smoke_phase == 3 && app.observed_playback()) {
                smoke_complete = true;
            }
        }
        if (args.smoke && std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Desktop smoke test timed out");

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::Begin("##cyaudiolab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        app.draw(dpi);
        ImGui::End();
        cyui::renderNotifications();
        ImGui::Render();
        const auto color = ImGui::ColorConvertU32ToFloat4(cyui::palette().bg0);
        SDL_SetRenderDrawColorFloat(renderer.get(), color.x, color.y, color.z, color.w);
        SDL_RenderClear(renderer.get());
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer.get());
        if (smoke_complete && !args.capture.empty()) {
            std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_RenderReadPixels(renderer.get(), nullptr), SDL_DestroySurface);
            if (!image || !SDL_SaveBMP(image.get(), path_text(args.capture).c_str())) throw std::runtime_error(SDL_GetError());
        }
        if (!SDL_RenderPresent(renderer.get())) throw std::runtime_error(SDL_GetError());
        if (smoke_complete) return 0;
        if (args.smoke) SDL_Delay(10);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return desktop(parse_arguments(argc, argv));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        const auto args = std::span(argv + 1, static_cast<std::size_t>(std::max(0, argc - 1)));
        if (std::ranges::none_of(args, [](const char* arg) { return std::string_view(arg) == "--smoke-test"; })) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "CyAudioLab", error.what(), nullptr);
        }
        return 1;
    }
}
