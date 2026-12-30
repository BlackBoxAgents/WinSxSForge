// The one window: the pages show what is known, and hand the work to three workers. The rules are in flow.cpp, the work is in tasks.cpp and core
#pragma once
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>
#include <windows.h>
#include "ai.h"
#include "controls.h"
#include "flow.h"
#include "tasks.h"
#include "worker.h"

namespace forge {

std::wstring errorOf(std::exception_ptr);                 // in words; "" for Cancelled
bool wasCancelled(std::exception_ptr);

class Frame {
public:
    explicit Frame(int show);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    int run();

private:
    // ---- frame.cpp: the window ----
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void created();
    int layoutFrame(int w, int h);
    void paintCaption(HDC);
    RECT captionButton(int hit) const;
    LRESULT hitTest(POINT screen) const;
    void systemMenu(POINT screen);
    void command(int id, int code);
    bool inUse(const std::wstring& path) const;            // an image or a temporary folder that must stay where it is now
    void close();
    void leave();
    void keepFocus();                                     // not on something that was hidden or disabled

    static constexpr UINT kNarrow = WM_APP + 20;          // the page has become narrow, or wide: the lists on Home show less, or more
    static constexpr UINT kAi = WM_APP + 21;              // the AI connection has something for the log
    enum class Page { Home, Updates, Apply, Copy };
    void go(Page);
    void show();                                          // all, after anything has changed
    void showFrame();
    void showNews();                                      // ten times a second while something runs

    // Heavy: staging, building and copying. Light: what takes seconds. Net: the catalog and downloads
    enum Thread { Heavy, Light, Net };
    // after: on this thread when the work ended, with what it threw
    void post(Thread, std::function<void(Progress&)> work, std::function<void(std::exception_ptr)> after);
    void dialog(std::function<void()>);                   // now, or after the one that is open
    void tell(const std::wstring& main, const std::wstring& more, bool good = false);
    void guard(const std::vector<std::wstring>& used, Progress&);             // guardOwn, for the jobs of the light worker
    void question(LPARAM);                                // of the heavy worker
    void stop(Busy);                                      // asks first
    void log(const std::wstring& text) { workers_[Heavy]->log(text); }
    void openFolder(const std::wstring& path, bool select, const std::wstring& orElse = L"", std::function<void(const std::wstring&)> failed = {});       // orElse: if path is not there. failed: says why it did not work. Without it a dialog does
    int menu(POINT screen, std::initializer_list<std::pair<int, std::pair<Icon, const wchar_t*>>> entries);                // the command that was chosen; id 0 is a line

    // ---- frame_home.cpp ----
    void makeHome();
    int layoutHome(int w, int h);
    void showHome();
    const HomeRow* selectedRow() const;
    const TempFolder* selectedTemp() const;
    void addFiles();
    void addDirectory();
    void readImages(const std::vector<std::wstring>& paths);
    void imageRead(const ImageRow&);
    void refresh();
    void refreshTemps();
    void saveImages();
    void withPlace();                                     // the folder that is being staged is in the list from the start
    void load();                                          // asks if something has to be decided
    void look(const ImageFile&, const Edition&, const std::wstring& but);       // which folder it gets, then the question and stage(). but: the folder that the user has chosen to delete first
    void stage(const ImageFile&, const Edition&, const StagePlan&, const std::wstring& but);
    void staged(std::exception_ptr, const Staged&);
    void unload();                                        // asks first
    void dropFolder(const std::wstring& path);            // deletes a temporary folder, with a bar in its row
    bool ready() const { return loaded_ && !loaded_->staging; }                // only then there is more than Home
    void drop();                                          // the loaded edition and the updates
    void remember();                                      // the list of updates, for the next Load of this WinSxS
    void rename();
    void forget();
    void remove();
    void homeMenu(int row, POINT);
    void tempMenu(int row, POINT);

    // ---- frame_updates.cpp ----
    void makeUpdates();
    int layoutUpdates(int w, int h);
    void showUpdates();
    void addUpdateFiles(const std::vector<std::wstring>& files);
    void addUpdateDirectory();
    void addIsoSxs();
    void tellMessages(const std::vector<Message>&);
    void takeOff();
    bool canErase() const;                                // the file of the selected update
    void eraseUpdate();                                   // asks first
    void openDownload();                                  // in frame_download.cpp: the window with the updates of the catalog

    // ---- frame_apply.cpp ----
    void makeApply();
    int layoutApply(int w, int h);
    void showApply();
    void showSteps();
    BuildOrder orderNow() const;
    std::wstring applyProblem() const;                    // why Process cannot be pressed
    void changedOrder();                                  // an earlier result is not about what is chosen now
    void askSpace();
    void process();
    void build();
    void built(const BuildResult&);
    void takeChoices();                                   // from the fields

    // ---- frame_copy.cpp ----
    void makeCopy();
    int layoutCopy(int w, int h);
    void showCopy();
    void refreshWims();
    void refreshDrives();
    void lookAtWim();                                     // what the chosen one is made of
    std::wstring target() const;                          // the folder, as it is typed or chosen
    std::wstring typedPlace() const;
    void showPlace();                                     // the one for the chosen WIM and kind, if one of them is another one now
    void showDrive();                                     // the drive of place_, or the one that is chosen
    void takeDrive();                                     // drive_ is the drive of place_ now
    void changePlace();                                   // the user changed place_
    void copy();

    // ---- frame_dialogs.cpp ----
    void mainMenu();
    void settings();
    void checkLog();
    void about();
    void report();

    // ---- frame_ai.cpp ----
    void setAi(bool);                                     // the connection for an AI program that reads
    void tellAi();                                        // gives it a copy of what is shown now
    void aiNews();

    HWND window_ = nullptr;
    Panel main_, home_, updates_, apply_, copy_;
    Grid *temps_ = nullptr, *list_ = nullptr, *ups_ = nullptr, *packs_ = nullptr, *steps_ = nullptr;
    std::unique_ptr<Worker> workers_[3];
    int jobs_[3]{};
    std::deque<std::function<void()>> dialogs_;
    Page page_ = Page::Home;
    bool slim_ = false, narrow_ = false, dialogOpen_ = false, closing_ = false, showing_ = false, stopping_ = false;
    int hot_ = 0, pressed_ = 0;                           // of the buttons in the title bar, as WM_NCHITTEST names them
    HWND focus_ = nullptr;                                // where the keyboard was when the window was left
    std::wstring status_ = L"Ready";                      // when nothing runs
    Choices choices_;
    std::unique_ptr<AiServer> ai_;                        // while the connection is on
    std::wstring lastError_;                              // what tell() said last, if it was bad

    Home images_;
    bool listLost_ = false;                               // images.txt could not be read, so it is not written either
    std::vector<HomeRow> rows_;
    std::wstring key_, temp_;                             // the selected row; the selected temporary folder, by its path
    std::vector<TempFolder> folders_;
    int reading_ = 0;                                     // images that are not read yet
    std::vector<Refused> foreign_;                        // that were added and are no Windows images

    struct Loaded {
        ImageFile image; Edition edition; std::wstring work, place, temp, oldPlace, oldImage;      // place: where it is staged. old: of the edition that was loaded before, and is again if the user keeps its folder. temp: "" while it is not staged
        std::wstring store; bool checkpoint = false;     // store: StagePlan::store. checkpoint: KB5043080 is in temp
        bool staging = false, begun = false, deleting = false; uint64_t bytes = 0; double part = 0;            // begun: what is reported is of the staging. deleting: of the folder before, or of what was made until Cancel
        std::optional<ImageDetails> details; std::vector<UpdateInfo> in;       // in: the updates that are in temp
        int number = 0;                                   // another one each time, so that late answers are known as such
    };
    std::optional<Loaded> loaded_;
    int loads_ = 0;
    struct Dropping { std::wstring path; double part = 0; };
    LoadButton button_ = LoadButton::Load;                // what the first button on Home does now
    std::optional<Dropping> dropping_;                    // the folder that is being deleted
    std::vector<UpdateRow> added_;
    std::map<std::wstring, KnownList> lists_;                      // the same for what was loaded before, by Loaded::store, until the program ends
    int update_ = -1;
    std::set<std::wstring> closedPacks_{L"features"};
    int looking_ = 0;                                     // files that are being looked into
    bool planning_ = false;                               // one of them is the image that is to be loaded

    struct Run { BuildOrder order; std::vector<Step> steps; std::vector<int> states; size_t now = 0; double part = 0, best = 0; std::wstring what; };     // states: 0 waiting, else StepState + 1
    std::optional<Run> run_;                              // the build that runs, or the last one
    std::optional<BuildResult> result_;
    std::vector<std::wstring> theirs_;                    // what guardOwn warned of: a remark of each build until the program ends
    Busy busy_ = Busy::None;                              // what the heavy worker does
    std::map<std::wstring, std::optional<uint64_t>> free_;                     // by folder

    std::vector<WimFile> wims_;
    std::wstring wim_, made_;                             // the chosen one, and what it is made of
    bool read_ = false;                                   // made_ is known. Until then nothing can be copied: it could go to the place of another Windows
    uint32_t family_ = 0;                                 // of made_
    Place place_;                                         // on the page. On a USB drive without the drive; "" for its top
    Place chosen_;                                        // with the USB drive that was chosen last
    bool always_ = false;                                 // place_ is the saved one. Else it counts for one copy, whatever is saved
    std::optional<std::tuple<std::wstring, Target, uint32_t>> placeOf_;               // what place_ was looked up for
    std::vector<Drive> drives_;
    std::wstring drive_, copied_; Tone copiedTone_ = Tone::Mute;               // copied_: how the last copy ended
    RepairMode repairMode_ = RepairMode::Online;
};

}
