// Dialogs and wizards of the pages. Each returns when it is closed.
#pragma once
#include "api.h"
#include "ui.h"

// What a dialog that works on several items did.
struct Batch {
    bool ok = false;      // closed with everything done
    bool changed = false; // some of it was done
    std::string message;
};

// --- Shared
Task<bool> editAcl(ClientPtr api, std::string title, std::string path);
Task<Json> trackJob(ClientPtr api, Json job, std::string title);  // null: goes on in the background
Task<bool> transfer(std::string title, std::string text, std::function<void(Progress, CancelFlag)> work); // false: cancelled
Task<> aboutDialog();
Task<> showJson(std::string title, Json value);
Task<std::string> openXmlFile(std::string title); // the text of a valid file, "" when cancelled
Task<Json> waitForJob(ClientPtr api, Json job, CancelFlag cancel, std::function<void(int)> progress = {});

// --- Images
struct WizardResult { bool ok = false, groupsCreated = false; Json job; std::vector<Json> jobs; };
Task<WizardResult> addImagesWizard(ClientPtr api, std::string group);
Task<bool> editImageGroup(ClientPtr api, Json group); // null: a new one
Task<Batch> deleteImageGroups(ClientPtr api, std::vector<Json> groups);
Task<bool> imageProperties(ClientPtr api, Json image, bool admin);
Task<Json> exportImage(ClientPtr api, Json image);    // the job, or null
Task<std::vector<Json>> copyImages(ClientPtr api, std::vector<Json> images, bool move, Strings targets);
Task<Json> replaceImage(ClientPtr api, Json image);

// --- Drivers
Task<WizardResult> addDriversWizard(ClientPtr api);
Task<WizardResult> driverPackWizard(ClientPtr api);
Task<bool> driverPackageProperties(ClientPtr api, Json package, bool admin);
Task<bool> addDriversToGroup(ClientPtr api, std::vector<Json> packages, Strings groups);
Task<bool> addPackagesToGroup(ClientPtr api, std::string group, std::vector<Json> packages);
Task<bool> newDriverGroup(ClientPtr api);
Task<std::string> driverGroupProperties(ClientPtr api, Json group, bool admin); // the name after saving, "" when nothing was saved
std::string describeFilters(const Json &filters);

// --- Computers and pending devices
Task<bool> addComputerWizard(ClientPtr api);
Task<bool> computerProperties(ClientPtr api, Json computer, bool admin, bool unattend);
Task<Batch> deleteDriverGroups(ClientPtr api, std::string question, std::vector<Json> groups); // and their packages, if the user wants
Task<Batch> deleteComputers(ClientPtr api, std::vector<Json> computers);
Task<Batch> approveDevices(ClientPtr api, std::vector<Json> devices); // none: all that wait
Task<Batch> rejectDevices(ClientPtr api, std::vector<Json> devices);
Task<> pendingDeviceProperties(Json device);

// --- Others
Task<bool> newTransmission(ClientPtr api, std::vector<Json> images);
Task<> jobProperties(ClientPtr api, std::vector<Json> jobs);
Task<> migrateFromWds(ClientPtr api);
