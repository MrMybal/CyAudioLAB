#include "session.hpp"
#include "updater.hpp"

#include <cy_audio_lab_tools/tools.hpp>
#include <cyui/CyUI.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

#ifndef CYAUDIOLAB_VERSION_TEXT
#define CYAUDIOLAB_VERSION_TEXT "0.1.0"
#endif

static_assert(CYUI_VERSION_NUM >= 10300, "CyAudioLab Desktop requires CyUI 1.3.0 or newer.");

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
// Strings shared with the panels use the module's catalog.
std::string tr_ui(const char* message) { return cyui::tr((std::string("CyAudioLab.") + message).c_str(), message); }

void translations() {
    ui::register_translations();
    const std::pair<const char*, const char*> french[]{
        {"Options", "Options"}, {"Diagnostics", "Diagnostics"},
        {"Language", "Langue"}, {"Theme", "Thème"}, {"Text size", "Taille du texte"}, {"Licenses", "Licences"},
        {"Analysis inputs", "Fichiers complémentaires des analyses"}, {"Second recording", "Second enregistrement"},
        {"ENF reference", "Référence ENF"}, {"C2PA sidecar", "Manifeste C2PA joint"}, {"Clear", "Effacer"},
        {"Models", "Modèles"}, {"Local model verified", "Modèle local vérifié"},
        {"Local model absent", "Modèle local absent"}, {"Shared model verified", "Modèle partagé vérifié"},
        {"Shared model absent", "Modèle absent du catalogue"}, {"Shared model not ready", "Modèle partagé indisponible"},
        {"CyModelHub unavailable", "CyModelHub inaccessible"}, {"Checking model catalog", "Consultation du catalogue"},
        {"Refresh models", "Actualiser les modèles"}, {"Install shared model", "Installer le modèle partagé"},
        {"Import model file", "Importer un fichier modèle"}, {"Get CyModelHub", "Télécharger CyModelHub"},
        {"Install CyModelHub or set CYMODELHUB_SERVICE to the service executable.",
            "Installez CyModelHub ou indiquez l’exécutable du service dans CYMODELHUB_SERVICE."},
        {"Install the model in Settings.", "Installez le modèle dans les réglages."},
        {"Copy log", "Copier le journal"}, {"No events yet.", "Aucun événement."},
        {"Open audio files", "Fichiers audio"}, {"JSON files", "Fichiers JSON"}, {"HTML files", "Fichiers HTML"},
        {"All files", "Tous les fichiers"}, {"Case changed", "Dossier modifié"},
        {"Save or discard changes to the current case before continuing.", "Enregistrez ou abandonnez les changements du dossier en cours."},
        {"Save and continue", "Enregistrer et continuer"}, {"Discard changes", "Abandonner les changements"}, {"Cancel", "Annuler"},
        {"Completed", "Terminé"}, {"Cancelled", "Annulé"}, {"Task in progress", "Traitement en cours"},
        {"Plugins", "Plugins"}, {"Plugin not loaded", "Plugin non chargé"}, {"Tool", "Outil"}, {"Kind", "Type"},
        {"Origin", "Origine"}, {"Built-in", "Intégré"}, {"Processing", "Traitement"},
        {"Processed excerpt", "Extrait traité"}, {"Reference recording", "Enregistrement de référence"},
        {"Analysis and processing tools. Copy a plugin library (.dll) into one of these folders, then restart CyAudioLab. A case records the plugin and its version, and its verification needs the same plugin.",
            "Outils d’analyse et de traitement. Copiez une bibliothèque de plugin (.dll) dans l’un de ces dossiers, puis redémarrez CyAudioLab. Un dossier enregistre le plugin et sa version, et sa vérification demande le même plugin."},
        {"An audio output is unavailable.", "Aucune sortie audio disponible."},
        {"ONNX Runtime is unavailable in this build.", "ONNX Runtime est indisponible dans cette compilation."},
        {"Engine and application", "Moteur et application"}, {"Model", "Modèle"},
        {"File", "Fichier"}, {"Case", "Dossier"}, {"View", "Affichage"}, {"Help", "Aide"},
        {"Open audio…", "Ouvrir un fichier audio…"}, {"Open case…", "Ouvrir un dossier…"},
        {"Save case", "Enregistrer le dossier"}, {"Save case as…", "Enregistrer le dossier sous…"}, {"Quit", "Quitter"},
        {"Verify the case (replay)", "Vérifier le dossier (rejeu)"}, {"Export HTML report…", "Exporter le rapport HTML…"},
        {"Export replay JSON…", "Exporter le rejeu en JSON…"}, {"Analysis", "Analyse"},
        {"Settings", "Réglages"}, {"Activity log", "Journal d’activité"},
        {"User manual", "Manuel d’utilisation"}, {"Keyboard shortcuts", "Raccourcis clavier"}, {"About CyAudioLab", "À propos de CyAudioLab"},
        {"Check for updates…", "Rechercher des mises à jour…"}, {"Update available", "Mise à jour disponible"},
        {"Updated from version", "Mis à jour depuis la version"},
        {"Could not open the CyInstaller window.", "Impossible d’ouvrir la fenêtre CyInstaller."},
        {"CyInstaller", "CyInstaller"},
        {"INVESTIGATION", "INVESTIGATION"}, {"APPLICATION", "APPLICATION"},
        {"Appearance", "Apparence"}, {"Density", "Densité"}, {"Compact", "Compacte"}, {"Comfortable", "Confortable"},
        {"Amber night", "Nuit ambrée"}, {"Mid grey", "Gris moyen"}, {"Light grey", "Gris clair"}, {"Violet", "Violet"}, {"Navy", "Marine"},
        {"Synthetic speech model", "Modèle de détection de voix de synthèse"},
        {"Files used by some analyses. You can also choose them from the Analyze tab of the Signal page.",
            "Fichiers utilisés par certaines analyses. Vous pouvez aussi les choisir dans l’onglet Analyser de la page Signal."},
        {"Choose…", "Choisir…"}, {"Not set", "Non défini"},
        {"Data folder", "Dossier de données"}, {"Open folder", "Ouvrir le dossier"},
        {"Models, preferences and logs are stored here.", "Les modèles, les préférences et le journal sont stockés ici."},
        {"About", "À propos"}, {"Version", "Version"},
        {"Local audio investigation: signal examination, forensic analyses, reproducible case files and reports.",
            "Investigation audio locale : examen du signal, analyses forensiques, dossiers reproductibles et rapports."},
        {"Open the user manual", "Ouvrir le manuel d’utilisation"},
        {"The offline manual was not found next to the application.", "Le manuel hors ligne est introuvable à côté de l’application."},
        {"Clear log", "Vider le journal"}, {"Queued", "Ajouté à la file d’attente"},
        {"queued analyses were cancelled.", "analyses en attente ont été annulées."},
        {"Unsaved case", "Dossier non enregistré"}, {"Modified", "Modifié"}, {"Saved", "Enregistré"},
        {"Ready", "Prêt"}, {"No source", "Aucune source"}, {"Cursor", "Curseur"},
        {"Shortcut", "Raccourci"}, {"Action", "Action"}, {"Close", "Fermer"},
        {"Open an audio file", "Ouvrir un fichier audio"}, {"Open a case", "Ouvrir un dossier"},
        {"Save the case", "Enregistrer le dossier"}, {"Save the case under a new name", "Enregistrer le dossier sous un autre nom"},
        {"Play or stop", "Lire ou arrêter"}, {"Cursor to the start of the selection", "Curseur au début de la sélection"},
        {"Run the selected analysis", "Lancer l’analyse choisie"}, {"Verify the case", "Vérifier le dossier"},
        {"Cancel the running task", "Annuler le traitement en cours"}, {"Go to a page", "Aller à une page"},
        {"Open the manual", "Ouvrir le manuel"}, {"Filter a list", "Filtrer une liste"},
        {"Mouse", "Souris"}, {"Wheel: zoom the time view · Shift+wheel: scroll · Middle drag: pan · Drag: select · Double-click: clear the selection",
            "Molette : zoom temporel · Maj+molette : défilement · Glisser avec le bouton du milieu : déplacement · Glisser : sélection · Double-clic : effacer la sélection"},
        {"Model files", "Fichiers modèle"}, {"Analysis requires the AASIST model.", "L’analyse demande le modèle AASIST."},
        {"Unsaved changes", "Modifications non enregistrées"}, {"Error", "Erreur"},
        {"Case details…", "Détails du dossier…"}, {"Repeat the passage", "Répéter le passage"},
    };
    cyui::TranslationCatalog catalog;
    for (const auto& [english, translation] : french) catalog.emplace(std::string("CyAudioLab.App.") + english, translation);
    catalog.emplace("Close", "Fermer"); // Translated by cyui::modalButtons with the English key.
    cyui::registerTranslations("fr", catalog);
}

struct Preferences {
    std::string language{"en"};
    std::string theme{"amber-night"};
    float font_scale{1};
    bool comfortable{};
};

constexpr std::array themes{"amber-night", "mid-grey", "light-grey", "violet", "navy"};
constexpr std::array theme_names{"Amber night", "Mid grey", "Light grey", "Violet", "Navy"};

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
        result.comfortable = json.value("comfortable", false);
        return result;
    } catch (const nlohmann::json::exception&) {
        return {};
    }
}

void write_preferences(const fs::path& file, const Preferences& preferences) {
    std::ofstream output(file);
    output << nlohmann::json{{"version", 1}, {"language", preferences.language}, {"theme", preferences.theme},
        {"fontScale", preferences.font_scale}, {"comfortable", preferences.comfortable}}.dump(2);
    output.close();
    if (!output) throw audio::Error(audio::ErrorCode::io, "Cannot save preferences");
}

void apply(const Preferences& preferences, float dpi) {
    cyui::Config style;
    style.themeKey = preferences.theme.c_str();
    style.density = preferences.comfortable ? cyui::Density::comfortable : cyui::Density::compact;
    style.dpiScale = dpi;
    cyui::apply(style);
    cyui::setLocale(preferences.language.c_str());
    ImGui::GetStyle().FontScaleMain = preferences.font_scale;
}

std::string clock_text() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm date{};
#ifdef _WIN32
    localtime_s(&date, &now);
#else
    localtime_r(&now, &date);
#endif
    char text[16];
    std::strftime(text, sizeof(text), "%H:%M:%S", &date);
    return text;
}

void open_location(const fs::path& path) {
    auto url = "file:///" + path_text(fs::absolute(path).generic_u8string());
    SDL_OpenURL(url.c_str());
}

struct WorkResult {
    std::shared_ptr<const app::Session> session;
    std::shared_ptr<const ui::SignalDisplay> detail_source;
    std::shared_ptr<const ui::SignalDisplay> spectrogram_detail;
    std::optional<app::Playback> playback;
    std::optional<app::Catalog> catalog;
    std::string error;
    bool cancelled{};
    bool quiet{};
};

class Jobs {
public:
    bool busy() const { return thread_.joinable(); }

    void start(auto work) {
        start_controlled([work = std::move(work)](const audio::OperationControl&) mutable { return work(); });
    }

    void start_controlled(auto work) {
        if (busy()) return;
        progress_.reset();
        thread_ = std::jthread([this, work = std::move(work)](std::stop_token stop) mutable {
            WorkResult result;
            try {
                const audio::OperationControl control{stop, [&](const auto& event) {
                    std::lock_guard lock(mutex_);
                    progress_ = ui::Progress::snapshot(event);
                }};
                result = audio::with_operation_control(control, [&] { return work(control); });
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

enum class Dialog { audio, open_case, save_case, html, json, comparison, enf, c2pa, model, plugin_reference };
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
        total_ = 0;
    }

    void play(app::Playback playback, const ui::ListeningOptions& options) {
        stop();
        if (playback.audio.interleaved.empty()) return;
        const SDL_AudioSpec input{SDL_AUDIO_F32, 1, playback.audio.sample_rate};
        stream_.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &input, nullptr, nullptr));
        if (!stream_) throw audio::Error(audio::ErrorCode::io, SDL_GetError());
        playback_ = std::move(playback);
        configure(options);
        feed();
        if (!SDL_ResumeAudioStreamDevice(stream_.get())) throw audio::Error(audio::ErrorCode::io, SDL_GetError());
    }

    // Loop and speed apply immediately; the speed changes the pitch as well.
    void configure(const ui::ListeningOptions& options) {
        loop_ = options.loop;
        if (stream_) SDL_SetAudioStreamFrequencyRatio(stream_.get(), std::clamp(options.speed, 0.25F, 2.0F));
    }

    std::optional<std::uint64_t> update() {
        if (!playback_) return {};
        const auto queued = SDL_GetAudioStreamQueued(stream_.get());
        if (queued < 0) {
            stop();
            return {};
        }
        const auto size = playback_->audio.interleaved.size();
        if (queued == 0 && fed_ == size && !loop_) {
            const auto last = playback_->begin + fed_;
            stop();
            return last;
        }
        // total_ counts every fed sample, including earlier loops: the played sample wraps within the buffer.
        const auto played = total_ - std::min<std::uint64_t>(total_, static_cast<std::uint64_t>(queued) / sizeof(float));
        const auto position = playback_->begin + played % size;
        if (queued < playback_->audio.sample_rate * static_cast<int>(sizeof(float)) / 4) feed();
        return position;
    }

    bool playing() const { return playback_.has_value(); }

private:
    void feed() {
        const auto& audio = playback_->audio;
        if (fed_ == audio.interleaved.size() && loop_) fed_ = 0;
        const auto count = std::min(audio.interleaved.size() - fed_, static_cast<std::size_t>(audio.sample_rate / 2));
        if (!count) return;
        if (!SDL_PutAudioStreamData(stream_.get(), audio.interleaved.data() + fed_, static_cast<int>(count * sizeof(float)))) {
            throw cy::audio::Error(cy::audio::ErrorCode::io, SDL_GetError());
        }
        fed_ += count;
        total_ += count;
        if (fed_ == audio.interleaved.size() && !loop_) SDL_FlushAudioStream(stream_.get());
    }

    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream_{nullptr, SDL_DestroyAudioStream};
    std::optional<app::Playback> playback_;
    std::size_t fed_{};
    std::uint64_t total_{};
    bool loop_{};
};

enum class AppPage { settings, log };

class Application {
public:
    Application(SDL_Window* window, fs::path data, Preferences preferences, bool audio_output)
        : window_(window), data_(std::move(data)), preferences_(std::move(preferences)),
          models_(data_ / "models"), session_(std::make_shared<app::Session>(app::empty_session(data_))), audio_output_(audio_output) {
        if (audio::onnx_available()) refresh_models();
        load_plugins();
    }

    // Built-in tools, then the libraries of the application and user plugin folders.
    void load_plugins() {
        auto registry = std::make_shared<audio::PluginRegistry>();
        audio::tools::register_builtin_plugins(*registry);
        for (const auto& folder : plugin_folders()) {
            for (auto& problem : registry->load_directory(folder)) {
                append_log(tr("Plugin not loaded") + ": " + path_text(problem.library.filename()) + " — " + problem.message);
                plugin_problems_.push_back(std::move(problem));
            }
        }
        plugins_ = std::move(registry);
    }

    std::vector<fs::path> plugin_folders() const {
        std::vector<fs::path> folders;
        if (const char* base = SDL_GetBasePath()) folders.push_back(make_path(base) / "plugins");
        folders.push_back(data_ / "plugins");
        return folders;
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
    void installer_notice(const std::string& message) { append_log(message); }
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
    // Loads the second half of the track as an unrecorded detailed view.
    void smoke_view() {
        const auto frames = session_->frames.value_or(0);
        handle(ui::ViewRequest{{ui::Tool::signal_preview, session_->stream, audio::FrameRange{frames / 2, frames}, {}, {}, {}}});
    }
    void smoke_zoom() {
        show_page(ui::Page::signal);
        const auto& signal = *session_->signal;
        const auto length = signal.coverage.end - signal.coverage.begin;
        const auto centre = signal.coverage.begin + length / 2;
        const auto span = std::min<std::uint64_t>(length / 2, signal.sample_rate / 40);
        workbench_.signal.waveform.view = {static_cast<double>(centre) / signal.sample_rate,
            static_cast<double>(centre + span) / signal.sample_rate};
    }
    bool smoke_zoom_ready() const {
        const auto& signal = *session_->signal;
        const auto frames = workbench_.signal.waveform.view.span() * signal.sample_rate;
        return spectrogram_detail_ && spectrogram_detail_->spectrogram_hop < signal.spectrogram_hop
            && spectrogram_detail_->coverage.end - spectrogram_detail_->coverage.begin <= 3 * (frames + 2);
    }
    // Three analyses requested at once: the first runs, the others wait in the queue.
    void smoke_queue() {
        for (const auto tool : {ui::Tool::channel_stats, ui::Tool::anomalies, ui::Tool::discontinuities}) {
            handle(ui::AnalysisRequest{tool, session_->stream, {}, {}, {}, {}});
        }
    }
    // A plugin analysis and a processed export, queued together.
    void smoke_plugins() {
        const auto frames = session_->frames.value_or(0);
        const ui::AnalysisRequest whole{ui::Tool::signal_preview, session_->stream, {}, {}, {}, {}};
        handle(ui::PluginAnalysis{whole, {"cy.noise_floor", {}, {}, {}, {}}, false});
        auto passage = whole;
        passage.frames = audio::FrameRange{0, std::min<std::uint64_t>(frames, 48000)};
        audio::PluginRun equalizer{"cy.equalizer", {}, {}, {}, {}};
        equalizer.parameters.values["preset"] = std::string("telephone");
        handle(ui::ExportProcessed{passage, {equalizer}, false});
    }
    bool queue_empty() const { return queue_.empty(); }
    void show_page(ui::Page page) {
        workbench_.page = page;
        app_page_.reset();
    }

    void exit() {
        if (jobs_.busy()) {
            queue_.clear();
            jobs_.cancel();
            closing_after_job_ = true;
        } else if (session_->dirty) confirmation_ = Confirmation::exit_app;
        else close_ = true;
    }

    void update() {
        if (auto result = spectrogram_jobs_.poll(); result && result->detail_source == session_->signal) {
            spectrogram_detail_ = std::move(result->spectrogram_detail);
        }
        if (auto result = jobs_.poll()) {
            if (!result->error.empty()) {
                continuation_.reset();
                drop_queue();
                fail(std::move(result->error));
            } else if (result->cancelled) {
                continuation_.reset();
                drop_queue();
                append_log(tr("Cancelled"));
                cyui::notify(tr("Cancelled").c_str());
            } else {
                if (result->session) {
                    if (session_->signal != result->session->signal) {
                        spectrogram_jobs_.cancel();
                        spectrogram_detail_.reset();
                    }
                    if (session_->revision != result->session->revision) {
                        player_.stop();
                        playhead_.reset();
                    }
                    session_ = std::move(result->session);
                }
                if (result->catalog) catalog_ = std::move(*result->catalog);
                if (result->playback) {
                    try { player_.play(std::move(*result->playback), workbench_.listening); }
                    catch (const std::exception& error) { player_.stop(); fail(error.what()); }
                }
                if (!result->quiet) {
                    append_log(tr("Completed") + (last_task_.empty() ? "" : ": " + last_task_));
                    if (result->session && queue_.empty()) cyui::notify(tr("Completed").c_str(), cyui::Tone::success);
                }
                if (continuation_) {
                    const auto action = *continuation_;
                    continuation_.reset();
                    continue_to(action);
                } else if (!queue_.empty()) {
                    auto next = std::move(queue_.front());
                    queue_.pop_front();
                    std::visit([&](auto&& request) { handle(std::move(request)); }, std::move(next));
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
        update_title();
    }

    // The whole window: menus, command bar, status bar, navigation and the current page.
    void draw(float dpi, app::Updater& updater) {
        const auto progress = jobs_.progress();
        const auto available_tools = tools();
        const auto* source = session_->source();
        const bool has_case = source || !session_->manifest.empty() || !session_->document.sources.empty();
        const auto inputs = ui::ToolInputs{inputs_.comparison, inputs_.enf_reference, inputs_.c2pa_sidecar, inputs_.plugin_reference,
            catalog_.usable()};
        const auto case_path = session_->manifest.empty() ? std::string() : path_text(session_->manifest);
        ui::WorkbenchData data;
        data.source_revision = session_->revision;
        data.source = source;
        data.stream_index = session_->stream;
        data.frame_count = session_->frames;
        data.playhead = playhead_;
        data.signal = session_->signal.get();
        data.document = has_case ? &session_->document : nullptr;
        data.replay = session_->replay.get();
        data.busy = jobs_.busy();
        data.progress = progress ? &*progress : nullptr;
        data.error = error_;
        data.tools = available_tools;
        data.playback_available = audio_output_;
        data.overview = session_->overview.get();
        data.inputs = &inputs;
        data.playing = player_.playing();
        data.dirty = session_->dirty;
        data.queued = queue_.size();
        data.case_path = case_path;
        data.plugins = plugins_.get();
        data.spectrogram_detail = spectrogram_detail_.get();
        data.refine_spectrogram_on_zoom = !spectrogram_jobs_.busy();

        const auto page_before = workbench_.page;
        shortcuts(data);
        menu_bar(data, updater);
        if (cyui::beginTopBar("##commands")) dispatch(ui::draw_command_bar("commands", workbench_, data));
        cyui::endTopBar();
        status_bar(data);
        sidebar(data);

        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
            | ImGuiWindowFlags_NoBringToFrontOnFocus;
        const cyui::ScopedVar padding(ImGuiStyleVar_WindowPadding, cyui::dp(14, 10));
        if (ImGui::Begin("##page", nullptr, flags)) {
            if (!app_page_) dispatch(ui::draw_page("workspace", workbench_.page, workbench_, data));
            else if (*app_page_ == AppPage::settings) settings(dpi);
            else activity_log();
        }
        ImGui::End();
        if (workbench_.page != page_before) app_page_.reset();
        draw_confirmation();
        draw_help();
    }

    void fail(std::string error) {
        error_ = std::move(error);
        append_log(tr("Error") + ": " + error_);
        cyui::notify(error_.c_str(), cyui::Tone::error, 6);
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
    std::optional<AppPage> app_page_;
    app::AnalysisInputs inputs_;
    app::Catalog catalog_;
    std::optional<std::uint64_t> playhead_;
    Player player_;
    std::string error_;
    std::string log_;
    std::string last_task_;
    std::string title_;
    std::shared_ptr<DialogMailbox> mailbox_{std::make_shared<DialogMailbox>()};
    std::optional<Confirmation> confirmation_;
    std::optional<Confirmation> continuation_;
    fs::path next_case_;
    std::optional<ui::Request> pending_analysis_;
    std::deque<ui::Request> queue_;
    std::shared_ptr<const audio::PluginRegistry> plugins_;
    std::vector<audio::PluginLoadProblem> plugin_problems_;
    bool close_{};
    bool closing_after_job_{};
    bool show_shortcuts_{};
    bool show_about_{};
    Jobs jobs_;
    Jobs spectrogram_jobs_;
    std::shared_ptr<const ui::SignalDisplay> spectrogram_detail_;

    std::vector<ui::Tool> tools() const {
        std::vector<ui::Tool> result;
        for (const auto tool : ui::default_tools) {
            if (tool == ui::Tool::synthetic_speech && !audio::onnx_available()) continue;
            if (tool == ui::Tool::c2pa && !audio::c2pa_available()) continue;
            result.push_back(tool);
        }
        return result;
    }

    void dispatch(std::vector<ui::Request> requests) {
        for (auto&& request : requests) std::visit([&](auto&& action) { handle(std::move(action)); }, request);
    }

    void drop_queue() {
        if (queue_.empty()) return;
        append_log(std::to_string(queue_.size()) + " " + tr("queued analyses were cancelled."));
        queue_.clear();
    }

    void append_log(const std::string& line) {
        const auto entry = clock_text() + "  " + line;
        log_ += entry + '\n';
        if (log_.size() > 128 * 1024) log_.erase(0, log_.find('\n', log_.size() / 2) + 1);
        std::ofstream output(data_ / "logs" / "desktop.log", std::ios::app);
        output << entry << '\n';
    }

    void update_title() {
        std::string title = "CyAudioLab";
        if (const auto* source = session_->source()) title += " — " + path_text(source->path.filename());
        if (session_->dirty) title += " *";
        if (title != title_) {
            title_ = title;
            SDL_SetWindowTitle(window_, title_.c_str());
        }
    }

    void run(auto action, std::string task = {}, bool quiet = false) {
        if (jobs_.busy()) return;
        error_.clear();
        last_task_ = std::move(task);
        jobs_.start([original = session_, action = std::move(action), quiet]() mutable {
            auto copy = std::make_shared<app::Session>(*original);
            action(*copy);
            WorkResult result;
            result.session = std::move(copy);
            result.quiet = quiet;
            return result;
        });
    }

    void refresh_models() {
        jobs_.start_controlled([models = models_](const auto& control) {
            WorkResult result;
            result.catalog = app::inspect_models(models, control);
            result.quiet = true;
            return result;
        });
    }

    void import_model(fs::path file) {
        if (jobs_.busy()) return;
        error_.clear();
        last_task_ = tr("Synthetic speech model");
        jobs_.start_controlled([models = models_, file = std::move(file)](const auto& control) {
            const auto& descriptor = audio::speech_detector_model();
            static_cast<void>(models.install(descriptor, file, control.stop));
            WorkResult result;
            result.catalog = app::inspect_models(models, control);
            return result;
        });
    }

    void install_shared_model() {
        if (jobs_.busy()) return;
        error_.clear();
        last_task_ = tr("Synthetic speech model");
        jobs_.start_controlled([models = models_](const auto& control) {
            WorkResult result;
            result.catalog = app::install_shared_model(models, control);
            return result;
        });
    }

    void choose(Dialog kind) {
        if (jobs_.busy() && kind != Dialog::comparison && kind != Dialog::enf && kind != Dialog::c2pa && kind != Dialog::plugin_reference) return;
        {
            std::lock_guard lock(mailbox_->mutex);
            if (mailbox_->pending) return;
            mailbox_->pending = true;
        }
        static constexpr SDL_DialogFileFilter audio_filters[]{{"Audio", "wav;flac;mp3;m4a;ogg;opus;aac;mp4;mov;mkv;wma;aiff;aif;caf;amr;3gp;webm"}, {"*", "*"}};
        static constexpr SDL_DialogFileFilter json[]{{"JSON", "json"}};
        static constexpr SDL_DialogFileFilter html[]{{"HTML", "html"}};
        static constexpr SDL_DialogFileFilter c2pa[]{{"C2PA", "c2pa"}};
        static constexpr SDL_DialogFileFilter onnx[]{{"ONNX", "onnx;bin"}};
        std::span<const SDL_DialogFileFilter> filters = json;
        if (kind == Dialog::audio || kind == Dialog::comparison || kind == Dialog::plugin_reference) filters = audio_filters;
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
        const auto name = path_text(dialog.file.filename());
        switch (dialog.kind) {
        case Dialog::audio: run([file = dialog.file](auto& session) { app::open_audio(session, file); }, name); break;
        case Dialog::open_case: run([file = dialog.file](auto& session) { app::open_case(session, file); }, name); break;
        case Dialog::save_case: run([file = dialog.file](auto& session) { app::save_project(session, file); }, name); break;
        case Dialog::html: run([file = dialog.file](auto& session) { app::export_html(session, file); }, name); break;
        case Dialog::json: run([file = dialog.file](auto& session) { app::export_json(session, file); }, name); break;
        case Dialog::comparison: inputs_.comparison = dialog.file; break;
        case Dialog::enf: inputs_.enf_reference = dialog.file; break;
        case Dialog::c2pa: inputs_.c2pa_sidecar = dialog.file; break;
        case Dialog::plugin_reference: inputs_.plugin_reference = dialog.file; break;
        case Dialog::model: import_model(dialog.file); break;
        }
        if (pending_analysis_) {
            auto request = std::move(*pending_analysis_);
            pending_analysis_.reset();
            std::visit([&](auto&& item) { handle(std::move(item)); }, std::move(request));
        }
    }

    void save() {
        if (session_->manifest.empty()) choose(Dialog::save_case);
        else run([](auto& session) { app::save_project(session, session.manifest); }, path_text(session_->manifest.filename()));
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
        case ui::FileAction::save_case_as: choose(Dialog::save_case); break;
        case ui::FileAction::replay_case:
            run([models = catalog_.for_analysis(models_), plugins = plugins_](auto& session) {
                session.replay = std::make_shared<audio::CaseReplayReport>(audio::replay_case(session.document, session.directory, &models,
                    plugins.get()));
            }, tr_ui("Verify the case"));
            break;
        case ui::FileAction::export_html: choose(Dialog::html); break;
        case ui::FileAction::export_json: choose(Dialog::json); break;
        case ui::FileAction::cancel_task:
            queue_.clear();
            jobs_.cancel();
            break;
        case ui::FileAction::stop_playback: player_.stop(); break;
        }
    }

    void handle(const ui::SelectSource& request) {
        const auto& sources = session_->document.sources;
        const auto found = std::ranges::find(sources, request.sha256, &audio::SourceFile::sha256);
        if (found != sources.end()) {
            run([index = static_cast<std::size_t>(found - sources.begin())](auto& session) { app::select_source(session, index); },
                path_text(found->path.filename()));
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
        last_task_.clear();
        jobs_.start([session = session_, selection = std::move(request.selection), start = playhead_, listening = request.listening,
                        plugins = plugins_, reference = inputs_.plugin_reference] {
            WorkResult result;
            result.playback = app::audition(*session, selection, start, listening, plugins.get(), reference);
            result.quiet = true;
            return result;
        });
    }

    void handle(ui::SaveAnnotation request) {
        run([annotation = std::move(request.value)](auto& session) mutable { app::save_annotation(session, std::move(annotation)); },
            tr_ui("Save annotation"));
    }

    void handle(const ui::DeleteAnnotation& request) {
        run([id = request.id](auto& session) { app::delete_annotation(session, id); }, tr_ui("Delete annotation"));
    }

    void handle(const ui::PlaybackSettings& request) {
        player_.configure(request.listening);
    }

    void handle(ui::EditCase request) {
        run([edit = std::move(request)](auto& session) mutable {
            app::update_case(session, std::move(edit.title), std::move(edit.information), std::move(edit.report));
        }, {}, true);
    }

    void handle(const ui::ViewRequest& request) {
        if (jobs_.busy()) return;
        run([selection = request.selection](auto& session) { app::load_view(session, selection); }, {}, true);
    }

    void handle(const ui::SpectrogramRequest& request) {
        if (!session_->signal) return;
        spectrogram_jobs_.start([source = session_->signal, request] {
            WorkResult result;
            result.detail_source = source;
            result.spectrogram_detail = std::make_shared<ui::SignalDisplay>(ui::refine_spectrogram(*source, request));
            return result;
        });
    }

    void handle(ui::ChooseInput request) {
        auto& file = request.input == ui::ToolInput::comparison ? inputs_.comparison
            : request.input == ui::ToolInput::enf_reference ? inputs_.enf_reference
            : request.input == ui::ToolInput::plugin_reference ? inputs_.plugin_reference : inputs_.c2pa_sidecar;
        if (request.clear) file.clear();
        else choose(request.input == ui::ToolInput::comparison ? Dialog::comparison
            : request.input == ui::ToolInput::enf_reference ? Dialog::enf
            : request.input == ui::ToolInput::plugin_reference ? Dialog::plugin_reference : Dialog::c2pa);
    }

    std::string plugin_name(std::string_view id) const {
        const auto* entry = plugins_ ? plugins_->find(id) : nullptr;
        return entry ? tr_ui(entry->plugin->descriptor().label.c_str()) : std::string(id);
    }

    // Puts a request behind the running task. Returns false when it must run now.
    bool enqueue(ui::Request request, const std::string& name) {
        if (!jobs_.busy()) return false;
        if (queue_.size() < 32) {
            queue_.push_back(std::move(request));
            cyui::notify((tr("Queued") + ": " + name).c_str(), cyui::Tone::info, 2.5F);
        }
        return true;
    }

    void handle(ui::PluginAnalysis request) {
        const auto name = plugin_name(request.run.plugin_id);
        if (enqueue(request, name)) return;
        if (request.reference_recording && inputs_.plugin_reference.empty()) {
            const auto* entry = plugins_->find(request.run.plugin_id);
            if (entry && entry->plugin->descriptor().requires_reference) {
                pending_analysis_ = std::move(request);
                choose(Dialog::plugin_reference);
                return;
            }
        }
        run([request, inputs = inputs_, plugins = plugins_](auto& session) { app::analyze_plugin(session, request, inputs, *plugins); }, name);
    }

    void handle(ui::ExportProcessed request) {
        const auto name = tr("Processed excerpt");
        if (enqueue(request, name)) return;
        run([request, inputs = inputs_, plugins = plugins_](auto& session) { app::export_processed(session, request, inputs, *plugins); }, name);
    }

    void handle(ui::AnalysisRequest request) {
        if (enqueue(request, tr_ui(ui::tool_info(request.tool).label))) return;
        if (request.tool == ui::Tool::comparison && inputs_.comparison.empty()) {
            pending_analysis_ = request;
            choose(Dialog::comparison);
        } else if (request.tool == ui::Tool::enf && inputs_.enf_reference.empty()) {
            pending_analysis_ = request;
            choose(Dialog::enf);
        } else if (request.tool == ui::Tool::synthetic_speech && !catalog_.usable()) {
            fail(tr("Install the model in Settings."));
        } else {
            run([request, inputs = inputs_, models = catalog_.for_analysis(models_)](auto& session) { app::analyze(session, request, inputs, models); },
                tr_ui(ui::tool_info(request.tool).label));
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

    // ------------------------------------------------------------ Shell

    void shortcuts(const ui::WorkbenchData& data) {
        auto& io = ImGui::GetIO();
        if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
        const auto chord = [](ImGuiKeyChord keys) { return ImGui::IsKeyChordPressed(keys); };
        if (chord(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_O)) handle(ui::FileAction::open_case);
        else if (chord(ImGuiMod_Ctrl | ImGuiKey_O)) handle(ui::FileAction::open_audio);
        if (chord(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) handle(ui::FileAction::save_case_as);
        else if (chord(ImGuiMod_Ctrl | ImGuiKey_S) && data.document) handle(ui::FileAction::save_case);
        if (chord(ImGuiKey_F5) && data.document) handle(ui::FileAction::replay_case);
        if (chord(ImGuiKey_F1)) open_manual();
        if (chord(ImGuiKey_Escape) && data.busy) handle(ui::FileAction::cancel_task);
        if (chord(ImGuiMod_Ctrl | ImGuiKey_Enter) || chord(ImGuiMod_Ctrl | ImGuiKey_KeypadEnter)) {
            if (auto request = ui::analysis_request(workbench_, data)) dispatch({std::move(*request)});
        }
        for (int i = 0; i < 5; ++i) {
            if (chord(ImGuiMod_Ctrl | (ImGuiKey_1 + i))) show_page(static_cast<ui::Page>(i));
        }
        if (!io.NavVisible && !io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
                if (auto request = ui::playback_request(workbench_, data)) dispatch({std::move(*request)});
            }
            if (ImGui::IsKeyPressed(ImGuiKey_L, false)) {
                workbench_.listening.loop = !workbench_.listening.loop;
                player_.configure(workbench_.listening);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Home, false) && data.source) {
                handle(ui::Seek{session_->stream, workbench_.use_range ? workbench_.frames.begin : 0});
            }
        }
    }

    void menu_bar(const ui::WorkbenchData& data, app::Updater& updater) {
        if (!ImGui::BeginMainMenuBar()) return;
        const bool busy = data.busy;
        if (ImGui::BeginMenu(label("File").c_str())) {
            if (ImGui::MenuItem(label("Open audio…").c_str(), "Ctrl+O", false, !busy)) handle(ui::FileAction::open_audio);
            if (ImGui::MenuItem(label("Open case…").c_str(), "Ctrl+Shift+O", false, !busy)) handle(ui::FileAction::open_case);
            ImGui::Separator();
            if (ImGui::MenuItem(label("Save case").c_str(), "Ctrl+S", false, data.document && !busy)) handle(ui::FileAction::save_case);
            if (ImGui::MenuItem(label("Save case as…").c_str(), "Ctrl+Shift+S", false, data.document && !busy)) handle(ui::FileAction::save_case_as);
            ImGui::Separator();
            if (ImGui::MenuItem(label("Quit").c_str(), "Alt+F4")) exit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label("Case").c_str())) {
            if (ImGui::MenuItem(label("Case details…").c_str(), nullptr, false, data.document && !busy)) {
                ui::begin_case_edit(workbench_, session_->document);
                app_page_.reset();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(label("Verify the case (replay)").c_str(), "F5", false, data.document && !busy)) {
                handle(ui::FileAction::replay_case);
                show_page(ui::Page::integrity);
            }
            if (ImGui::MenuItem(label("Export HTML report…").c_str(), nullptr, false, data.document && !busy)) handle(ui::FileAction::export_html);
            if (ImGui::MenuItem(label("Export replay JSON…").c_str(), nullptr, false, data.replay && !busy)) handle(ui::FileAction::export_json);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label("Analysis").c_str(), data.source != nullptr)) {
            const char* category = nullptr;
            for (const auto& info : ui::tool_catalog()) {
                const auto tool = info.tool;
                if (category && std::string_view(category) != info.category) ImGui::Separator();
                category = info.category;
                const bool enabled = std::ranges::find(data.tools, tool) != data.tools.end();
                if (ImGui::MenuItem(cyui::trLabel((std::string("CyAudioLab.") + info.label).c_str(), info.label).c_str(), nullptr,
                        workbench_.tool == tool, enabled)) {
                    workbench_.tool = tool;
                    workbench_.inspector_tab = 1;
                    show_page(ui::Page::signal);
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label("View").c_str())) {
            for (int i = 0; i < 5; ++i) {
                const auto page = static_cast<ui::Page>(i);
                const auto shortcut = "Ctrl+" + std::to_string(i + 1);
                if (ImGui::MenuItem(cyui::trLabel((std::string("CyAudioLab.") + ui::page_label(page)).c_str(), ui::page_label(page)).c_str(),
                        shortcut.c_str(), !app_page_ && workbench_.page == page)) show_page(page);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(label("Settings").c_str(), nullptr, app_page_ == AppPage::settings)) app_page_ = AppPage::settings;
            if (ImGui::MenuItem(label("Activity log").c_str(), nullptr, app_page_ == AppPage::log)) app_page_ = AppPage::log;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label("Help").c_str())) {
            if (ImGui::MenuItem(label("User manual").c_str(), "F1")) open_manual();
            if (ImGui::MenuItem(label("Keyboard shortcuts").c_str())) show_shortcuts_ = true;
            if (ImGui::MenuItem(label("Check for updates…").c_str(), nullptr, false, updater.installed() && !updater.busy())
                && !updater.open_window(false, preferences_.language)) fail(tr("Could not open the CyInstaller window."));
            ImGui::Separator();
            if (ImGui::MenuItem(label("About CyAudioLab").c_str())) show_about_ = true;
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    void status_bar(const ui::WorkbenchData& data) {
        if (cyui::beginStatusBar("##status")) {
            if (const auto* track = data.source ? detail_track(*data.source, data.stream_index) : nullptr) {
                const auto duration = data.frame_count && track->sample_rate > 0
                    ? ui::format_time(static_cast<double>(*data.frame_count) / track->sample_rate) : std::string("--:--");
                cyui::statusText(cyui::Tone::neutral, "%s   ·   %s   ·   %d Hz   ·   %d ch   ·   %s", path_text(data.source->path.filename()).c_str(),
                    track->codec.c_str(), track->sample_rate, track->channels, duration.c_str());
                ImGui::SameLine(0, cyui::dp(18));
                cyui::statusText(cyui::Tone::neutral, "SHA-256 %s…", data.source->sha256.substr(0, 12).c_str());
                cyui::tooltip(data.source->sha256.c_str());
            } else {
                cyui::statusText(cyui::Tone::neutral, "%s", tr("No source").c_str());
            }
            ImGui::SameLine(0, cyui::dp(18));
            if (data.document) {
                const auto state = session_->manifest.empty() ? tr("Unsaved case") : data.dirty ? tr("Modified") : tr("Saved");
                cyui::statusText(data.dirty ? cyui::Tone::warning : cyui::Tone::neutral, "%s", state.c_str());
                if (!session_->manifest.empty()) cyui::tooltip(path_text(session_->manifest).c_str());
            }
            ImGui::SameLine(0, cyui::dp(18));
            if (!error_.empty()) {
                cyui::statusText(cyui::Tone::error, "%s", error_.c_str());
                cyui::tooltip(error_.c_str());
            } else if (data.busy) {
                cyui::statusText(cyui::Tone::info, "%s%s", tr("Task in progress").c_str(),
                    data.queued ? (" (+" + std::to_string(data.queued) + ")").c_str() : "");
            } else {
                cyui::statusText(cyui::Tone::neutral, "%s", tr("Ready").c_str());
            }
        }
        cyui::endStatusBar();
    }

    static const audio::AudioTrack* detail_track(const audio::SourceFile& source, int stream) {
        for (const auto& track : source.media.audio_tracks) {
            if (track.stream_index == stream) return &track;
        }
        return nullptr;
    }

    void sidebar(const ui::WorkbenchData& data) {
        if (cyui::beginSidebar("##navigation", 196)) {
            cyui::sidebarHeader("CYAUDIOLAB", CYAUDIOLAB_VERSION_TEXT);
            cyui::sidebarGroup(tr("INVESTIGATION").c_str());
            for (int i = 0; i < 5; ++i) {
                const auto page = static_cast<ui::Page>(i);
                std::string badge;
                if (data.document && page == ui::Page::results) {
                    if (const auto count = ui::result_count(*data.document)) badge = std::to_string(count);
                } else if (data.document && page == ui::Page::annotations && !data.document->annotations.empty()) {
                    badge = std::to_string(data.document->annotations.size());
                } else if (page == ui::Page::integrity && data.replay) {
                    badge = data.replay->matches_recorded ? "OK" : "!";
                }
                const auto text = cyui::tr((std::string("CyAudioLab.") + ui::page_label(page)).c_str(), ui::page_label(page));
                if (cyui::sidebarItem(ui::page_icon(page), text.c_str(), !app_page_ && workbench_.page == page,
                        badge.empty() ? nullptr : badge.c_str())) show_page(page);
            }
            cyui::sidebarGroup(tr("APPLICATION").c_str());
            if (cyui::sidebarItem(cyui::icon::settings, tr("Settings").c_str(), app_page_ == AppPage::settings)) app_page_ = AppPage::settings;
            if (cyui::sidebarItem(cyui::icon::document, tr("Activity log").c_str(), app_page_ == AppPage::log)) app_page_ = AppPage::log;
            if (cyui::sidebarItem(cyui::icon::help, tr("User manual").c_str(), false)) open_manual();
        }
        cyui::endSidebar();
    }

    std::optional<fs::path> manual() const {
        std::vector<fs::path> candidates;
        if (const char* base = SDL_GetBasePath()) {
            const auto root = make_path(base);
            candidates.push_back(root / "Documentation" / "Documentation.html");
            candidates.push_back(root.parent_path().parent_path() / "Documentation" / "Documentation.html");
        }
#ifdef CYAUDIOLAB_SOURCE_DIR
        candidates.push_back(make_path(CYAUDIOLAB_SOURCE_DIR) / "Documentation" / "Documentation.html");
#endif
        for (const auto& candidate : candidates) {
            std::error_code error;
            if (fs::is_regular_file(candidate, error)) return candidate;
        }
        return std::nullopt;
    }

    void open_manual() {
        if (const auto file = manual()) {
            auto url = "file:///" + path_text(fs::absolute(*file).generic_u8string());
            url += preferences_.language == "fr" ? "#/fr/overview" : "#/en/overview";
            SDL_OpenURL(url.c_str());
        } else {
            fail(tr("The offline manual was not found next to the application."));
        }
    }

    void draw_help() {
        if (cyui::beginModal(label("Keyboard shortcuts").c_str(), &show_shortcuts_, 560)) {
            constexpr std::pair<const char*, const char*> rows[]{
                {"Ctrl+O", "Open an audio file"}, {"Ctrl+Shift+O", "Open a case"}, {"Ctrl+S", "Save the case"},
                {"Ctrl+Shift+S", "Save the case under a new name"}, {"Space", "Play or stop"}, {"L", "Repeat the passage"},
                {"Home", "Cursor to the start of the selection"}, {"Ctrl+Enter", "Run the selected analysis"},
                {"F5", "Verify the case"}, {"Esc", "Cancel the running task"}, {"Ctrl+1 … Ctrl+5", "Go to a page"},
                {"Ctrl+F", "Filter a list"}, {"F1", "Open the manual"}};
            if (ImGui::BeginTable("##shortcuts", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(label("Shortcut").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(140));
                ImGui::TableSetupColumn(label("Action").c_str());
                ImGui::TableHeadersRow();
                for (const auto& [keys, action] : rows) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    cyui::kbd(keys);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(tr(action).c_str());
                }
                ImGui::EndTable();
            }
            cyui::sectionTitle(tr("Mouse").c_str());
            ImGui::PushTextWrapPos(0);
            cyui::textDim("%s", tr("Wheel: zoom the time view · Shift+wheel: scroll · Middle drag: pan · Drag: select · Double-click: clear the selection").c_str());
            ImGui::PopTextWrapPos();
            cyui::modalButtons("Close", nullptr);
            cyui::endModal();
        }
        if (cyui::beginModal(label("About CyAudioLab").c_str(), &show_about_, 520)) {
            cyui::heading("CyAudioLab", 1);
            cyui::textDim("%s %s · CyUI %s", tr("Version").c_str(), CYAUDIOLAB_VERSION_TEXT, CYUI_VERSION);
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(tr("Local audio investigation: signal examination, forensic analyses, reproducible case files and reports.").c_str());
            ImGui::PopTextWrapPos();
            licenses();
            cyui::modalButtons("Close", nullptr);
            cyui::endModal();
        }
    }

    void licenses() {
        const auto& descriptor = audio::speech_detector_model();
        cyui::sectionTitle(tr("Licenses").c_str());
        cyui::textDim("%s · MIT   |   CyModelHub Client · MIT   |   CyUI · MIT   |   Dear ImGui · MIT", tr("Engine and application").c_str());
        cyui::textDim("SDL · zlib   |   FFmpeg · LGPL   |   %s AASIST · %s", tr("Model").c_str(), descriptor.license.c_str());
    }

    void draw_confirmation() {
        if (!confirmation_) return;
        const auto title = label("Case changed");
        if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
        if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted(tr("Save or discard changes to the current case before continuing.").c_str());
        cyui::space(6);
        if (cyui::primaryButton(label("Save and continue").c_str())) {
            continuation_ = confirmation_;
            confirmation_.reset();
            ImGui::CloseCurrentPopup();
            save();
        }
        ImGui::SameLine();
        if (cyui::dangerButton(label("Discard changes").c_str())) {
            const auto action = *confirmation_;
            confirmation_.reset();
            ImGui::CloseCurrentPopup();
            continue_to(action);
        }
        ImGui::SameLine();
        if (cyui::button(label("Cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            confirmation_.reset();
            next_case_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ------------------------------------------------------------ Application pages

    void plugins_section() {
        if (!cyui::beginSection(tr("Plugins").c_str())) return;
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", tr("Analysis and processing tools. Copy a plugin library (.dll) into one of these folders, then restart "
            "CyAudioLab. A case records the plugin and its version, and its verification needs the same plugin.").c_str());
        ImGui::PopTextWrapPos();
        for (const auto& folder : plugin_folders()) {
            const cyui::ScopedID id(path_text(folder).c_str());
            if (cyui::iconTextButton(cyui::icon::folder, path_text(folder).c_str(), cyui::Variant::ghost)) {
                std::error_code error;
                fs::create_directories(folder, error);
                const auto url = "file:///" + path_text(folder.generic_u8string());
                SDL_OpenURL(url.c_str());
            }
        }
        for (const auto& problem : plugin_problems_) {
            cyui::callout(cyui::Tone::warning, (path_text(problem.library.filename()) + ": " + problem.message).c_str());
        }
        if (plugins_) {
            constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##plugins", 4, flags)) {
                ImGui::TableSetupColumn(tr("Tool").c_str());
                ImGui::TableSetupColumn(tr("Kind").c_str());
                ImGui::TableSetupColumn(tr("Version").c_str());
                ImGui::TableSetupColumn(tr("Origin").c_str());
                ImGui::TableHeadersRow();
                for (const auto& entry : plugins_->entries()) {
                    const auto& descriptor = entry.plugin->descriptor();
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(tr_ui(descriptor.label.c_str()).c_str());
                    cyui::tooltip((descriptor.id + "\n" + tr_ui(descriptor.summary.c_str())).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(tr(descriptor.kind == audio::PluginKind::analyzer ? "Analysis" : "Processing").c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(descriptor.version.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(entry.origin.builtin ? tr("Built-in").c_str() : path_text(entry.origin.library.filename()).c_str());
                }
                ImGui::EndTable();
            }
        }
        cyui::endSection();
    }

    void input(const char* name, Dialog kind, fs::path& file) {
        const cyui::ScopedID id(name);
        cyui::property(tr(name).c_str());
        if (file.empty()) {
            if (cyui::button(label("Choose…").c_str(), cyui::Variant::outline)) choose(kind);
            ImGui::SameLine();
            cyui::textFaint("%s", tr("Not set").c_str());
            return;
        }
        if (cyui::button((path_text(file.filename()) + "###file").c_str())) choose(kind);
        cyui::tooltip(path_text(file).c_str());
        ImGui::SameLine();
        if (cyui::iconButton(cyui::icon::close, tr("Clear").c_str())) file.clear();
    }

    void settings(float dpi) {
        cyui::panelHeader(tr("Settings").c_str());
        bool modified = false;
        if (cyui::beginSection(tr("Appearance").c_str())) {
            if (cyui::beginProperties("##appearance", 170)) {
                cyui::property(tr("Language").c_str());
                ImGui::SetNextItemWidth(cyui::dp(260));
                if (ImGui::BeginCombo("##locale", preferences_.language == "fr" ? "Français" : "English")) {
                    if (ImGui::Selectable("English", preferences_.language == "en")) { preferences_.language = "en"; modified = true; }
                    if (ImGui::Selectable("Français", preferences_.language == "fr")) { preferences_.language = "fr"; modified = true; }
                    ImGui::EndCombo();
                }
                cyui::property(tr("Theme").c_str());
                const auto current = std::ranges::find(themes, preferences_.theme) - themes.begin();
                ImGui::SetNextItemWidth(cyui::dp(260));
                if (ImGui::BeginCombo("##theme", tr(theme_names[static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(current, 0, 4))]).c_str())) {
                    for (std::size_t i = 0; i < themes.size(); ++i) {
                        if (ImGui::Selectable(label(theme_names[i]).c_str(), preferences_.theme == themes[i])) {
                            preferences_.theme = themes[i];
                            modified = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                cyui::property(tr("Density").c_str());
                const auto compact = tr("Compact");
                const auto comfortable = tr("Comfortable");
                const char* densities[]{compact.c_str(), comfortable.c_str()};
                int density = preferences_.comfortable ? 1 : 0;
                if (cyui::segmented("##density", densities, 2, &density, cyui::dp(260))) {
                    preferences_.comfortable = density == 1;
                    modified = true;
                }
                cyui::property(tr("Text size").c_str());
                modified |= cyui::sliderBar("##font-size", &preferences_.font_scale, .8F, 1.6F, "%.2fx", cyui::dp(260));
                cyui::endProperties();
            }
            cyui::endSection();
        }
        if (modified) {
            apply(preferences_, dpi);
            try { write_preferences(data_ / "settings" / "ui-preferences.json", preferences_); }
            catch (const std::exception& error) { fail(error.what()); }
        }
        if (cyui::beginSection(tr("Analysis inputs").c_str())) {
            ImGui::PushTextWrapPos(0);
            cyui::textDim("%s", tr("Files used by some analyses. You can also choose them from the Analyze tab of the Signal page.").c_str());
            ImGui::PopTextWrapPos();
            if (cyui::beginProperties("##analysis-inputs", 170)) {
                input("Second recording", Dialog::comparison, inputs_.comparison);
                input("ENF reference", Dialog::enf, inputs_.enf_reference);
                input("C2PA sidecar", Dialog::c2pa, inputs_.c2pa_sidecar);
                input("Reference recording", Dialog::plugin_reference, inputs_.plugin_reference);
                cyui::endProperties();
            }
            cyui::endSection();
        }
        plugins_section();
        if (cyui::beginSection(tr("Synthetic speech model").c_str())) {
            const auto& descriptor = audio::speech_detector_model();
            if (cyui::beginProperties("##model", 170)) {
                cyui::property(tr("Model").c_str());
                cyui::textDim("%s  ·  %s  ·  %.2f MiB", descriptor.id.c_str(), descriptor.license.c_str(),
                    static_cast<double>(descriptor.byte_size) / 1048576);
                cyui::property("Local");
                cyui::badge(tr(catalog_.local ? "Local model verified" : "Local model absent").c_str(),
                    catalog_.local ? cyui::Tone::success : cyui::Tone::warning);
                cyui::property("CyModelHub");
                constexpr std::array hub_status{"Checking model catalog", "Shared model absent", "Shared model not ready",
                    "Shared model verified", "CyModelHub unavailable"};
                const auto hub = static_cast<std::size_t>(catalog_.hub);
                cyui::badge(tr(hub_status[hub]).c_str(),
                    catalog_.hub == app::HubState::ready ? cyui::Tone::success : catalog_.hub == app::HubState::unavailable ? cyui::Tone::warning : cyui::Tone::info);
                if (!catalog_.shared_file.empty()) cyui::tooltip(path_text(catalog_.shared_file).c_str());
                else if (!catalog_.detail.empty()) cyui::tooltip(catalog_.detail.c_str());
                cyui::endProperties();
            }
            if (!audio::onnx_available()) cyui::callout(cyui::Tone::info, tr("ONNX Runtime is unavailable in this build.").c_str());
            if (catalog_.hub == app::HubState::unavailable) {
                cyui::callout(cyui::Tone::warning, tr("Install CyModelHub or set CYMODELHUB_SERVICE to the service executable.").c_str());
                if (cyui::button(label("Get CyModelHub").c_str()) && !SDL_OpenURL("https://github.com/MrMybal/CyModelHub/releases/latest")) {
                    fail(SDL_GetError());
                }
            }
            const cyui::ScopedDisabled disabled(jobs_.busy() || !audio::onnx_available());
            if (cyui::button(label("Refresh models").c_str())) refresh_models();
            ImGui::SameLine();
            if (cyui::button(label("Import model file").c_str())) choose(Dialog::model);
            if (catalog_.can_install && !catalog_.usable()) {
                ImGui::SameLine();
                if (cyui::primaryButton(label("Install shared model").c_str())) install_shared_model();
            }
            cyui::endSection();
        }
        if (cyui::beginSection(tr("Data folder").c_str())) {
            cyui::textMono("%s", path_text(data_).c_str());
            cyui::textDim("%s", tr("Models, preferences and logs are stored here.").c_str());
            if (cyui::button(label("Open folder").c_str())) open_location(data_);
            cyui::endSection();
        }
        if (cyui::beginSection(tr("About").c_str())) {
            cyui::textDim("CyAudioLab %s", CYAUDIOLAB_VERSION_TEXT);
            if (!audio_output_) cyui::callout(cyui::Tone::warning, tr("An audio output is unavailable.").c_str());
            if (cyui::button(label("Open the user manual").c_str())) open_manual();
            licenses();
            cyui::endSection();
        }
    }

    void activity_log() {
        cyui::panelHeader(tr("Activity log").c_str());
        if (cyui::iconTextButton(cyui::icon::copy, label("Copy log").c_str())) ImGui::SetClipboardText(log_.c_str());
        ImGui::SameLine();
        if (cyui::iconTextButton(cyui::icon::trash, label("Clear log").c_str())) log_.clear();
        ImGui::SameLine();
        if (cyui::iconTextButton(cyui::icon::folder, label("Open folder").c_str())) open_location(data_ / "logs");
        cyui::space(4);
        if (log_.empty()) {
            cyui::emptyState(tr("No events yet.").c_str(), "", cyui::icon::document);
            return;
        }
        const cyui::ScopedFont mono(cyui::monoFont());
        ImGui::InputTextMultiline("##diagnostics", log_.data(), log_.size() + 1, {-1, -1}, ImGuiInputTextFlags_ReadOnly);
    }
};

struct DesktopArgs {
    fs::path data;
    fs::path input;
    fs::path capture;
    bool smoke{};
    std::optional<int> capture_page;
    std::string updated_from;
};

DesktopArgs parse_arguments(int argc, char** argv) {
    DesktopArgs args;
    for (int i = 1; i < argc; ++i) {
        const std::string_view token(argv[i]);
        if (token == "--data-dir" && i + 1 < argc) args.data = make_path(argv[++i]);
        else if (token == "--capture" && i + 1 < argc) args.capture = make_path(argv[++i]);
        else if (token == "--capture-page" && i + 1 < argc) args.capture_page = std::clamp(std::atoi(argv[++i]), 0, 4);
        else if (token == "--cy-updated-from" && i + 1 < argc) args.updated_from = argv[++i];
        else if (token == "--smoke-test") args.smoke = true;
        else if (token.starts_with("-") || !args.input.empty()) throw std::runtime_error("Invalid command line");
        else args.input = make_path(token);
    }
    return args;
}

int desktop(DesktopArgs args) {
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    struct SDLGuard { ~SDLGuard() { SDL_Quit(); } } sdl;
    if (args.data.empty()) {
        if (const auto* base = SDL_GetBasePath()) {
            const auto root = make_path(base);
            std::error_code error;
            const auto marker = root / "_cyinstall" / "portable.json";
            if (fs::is_regular_file(marker, error)) {
                std::ifstream input(marker);
                const auto identity = nlohmann::json::parse(input);
                if (identity.value("portable_format", 0) != 1 || identity.value("app_id", "") != "mrmybal.cyaudiolab")
                    throw std::runtime_error("Invalid CyAudioLab portable marker");
                const auto portable_root = fs::weakly_canonical(root);
                args.data = fs::weakly_canonical(root / "UserData");
                const auto relative = args.data.lexically_relative(portable_root);
                if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
                    throw std::runtime_error("Portable data directory escapes the application folder");
            }
        }
    }
    app::Updater updater(args.data);
    const bool audio_output = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (args.data.empty()) {
        std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("CyLabs", "CyAudioLab"), SDL_free);
        if (!pref) throw std::runtime_error(SDL_GetError());
        args.data = make_path(pref.get());
    }
    fs::create_directories(args.data / "settings");
    fs::create_directories(args.data / "logs");
    const auto preferences = read_preferences(args.data / "settings" / "ui-preferences.json");
    const auto startup = updater.startup();
    if (startup.code == 103 && updater.open_window(true, preferences.language)) return 0;
    const auto flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (args.smoke ? SDL_WINDOW_HIDDEN : 0);
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(SDL_CreateWindow("CyAudioLab", 1480, 920, flags), SDL_DestroyWindow);
    if (!window) throw std::runtime_error(SDL_GetError());
    SDL_SetWindowMinimumSize(window.get(), 900, 600);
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
    if (startup.code != 0) app.installer_notice("CyInstaller · " + startup.detail);
    bool first_frame = true;

    int smoke_phase = 0;
    int capture_frames = 0;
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
        if (auto result = updater.poll()) {
            if (result->code == 100 || result->code == 102) {
                const auto message = tr("Update available") + " · " + result->version;
                app.installer_notice(message);
                cyui::notify(message.c_str());
            } else if (result->code != 0) {
                app.installer_notice("CyInstaller · " + result->detail);
            }
        }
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
                app.smoke_view();
                ++smoke_phase;
            } else if (smoke_phase == 4) {
                const auto* signal = app.session().signal.get();
                if (!signal || !app.session().frames || signal->coverage.begin != *app.session().frames / 2
                    || !app.session().document.channel_stats.empty()) {
                    throw std::runtime_error("Desktop detailed view was not loaded or was recorded");
                }
                app.smoke_queue();
                ++smoke_phase;
            } else if (smoke_phase == 5 && app.queue_empty()) {
                const auto& document = app.session().document;
                if (document.channel_stats.size() != 1 || document.discontinuity_inspections.size() != 1
                    || !std::ranges::any_of(document.analyses, [](const audio::RecordedAnalysis& record) {
                        return std::holds_alternative<std::vector<audio::Finding>>(record.measurements);
                    })) {
                    throw std::runtime_error("Desktop analysis queue did not run every request");
                }
                app.smoke_plugins();
                ++smoke_phase;
            } else if (smoke_phase == 6 && app.queue_empty()) {
                const auto& document = app.session().document;
                if (document.plugin_analyses.size() != 1 || document.processed_excerpts.size() != 1) {
                    throw std::runtime_error("Desktop plugin analysis or processed export did not run");
                }
                app.smoke_zoom();
                ++smoke_phase;
            } else if (smoke_phase == 7 && app.smoke_zoom_ready()) {
                if (args.capture_page) app.show_page(static_cast<ui::Page>(*args.capture_page));
                ++smoke_phase;
            } else if (smoke_phase == 8 && !updater.busy() && ++capture_frames > 3) {
                smoke_complete = true;
            }
        }
        if (args.smoke && std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Desktop smoke test timed out");

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        app.draw(dpi, updater);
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
        if (first_frame) {
            first_frame = false;
            if (startup.code == 0) updater.ready(!args.smoke);
            if (!args.updated_from.empty()) app.installer_notice(tr("Updated from version") + " " + args.updated_from);
        }
        if (smoke_complete) return 0;
        if (args.smoke) SDL_Delay(10);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::printf("CyAudioLab %s\n", CYAUDIOLAB_VERSION_TEXT);
        return 0;
    }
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
