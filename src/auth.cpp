#include "auth.hpp"

#include <pwd.h>
#include <security/pam_appl.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <utility>

namespace {

void wipe(std::string& text) {
    if (!text.empty()) explicit_bzero(text.data(), text.size());
    text.clear();
}

struct Conversation {
    const std::string* password;
};

int converse(int count, const pam_message** messages, pam_response** responses, void* data) {
    const auto& conversation = *static_cast<Conversation*>(data);
    auto* answers = static_cast<pam_response*>(std::calloc(static_cast<std::size_t>(count), sizeof(pam_response)));
    if (!answers) return PAM_BUF_ERR;
    for (int i = 0; i < count; ++i) {
        const int style = messages[i]->msg_style;
        if (style == PAM_PROMPT_ECHO_OFF || style == PAM_PROMPT_ECHO_ON) {
            answers[i].resp = strdup(conversation.password->c_str());
            if (!answers[i].resp) {
                for (int j = 0; j < i; ++j) std::free(answers[j].resp);
                std::free(answers);
                return PAM_BUF_ERR;
            }
        }
    }
    *responses = answers;
    return PAM_SUCCESS;
}

std::string chooseService() {
    if (const char* wanted = std::getenv("NEWSHELL_PAM_SERVICE"); wanted && *wanted) return wanted;
    std::error_code error;
    for (const char* name : {"newshell", "shell-new", "system-auth", "login"}) {
        if (std::filesystem::exists(std::string("/etc/pam.d/") + name, error)) return name;
    }
    return "login";
}

}  // namespace

Authenticator::Authenticator() {
    const passwd* entry = getpwuid(getuid());
    user_ = entry && entry->pw_name ? entry->pw_name : "";
    service_ = chooseService();
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

Authenticator::~Authenticator() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
        wipe(pending_);
    }
    wake_.notify_all();
    thread_.join();
    close(event_);
}

bool Authenticator::submit(std::string& password) {
    if (busy_) return false;
    {
        const std::lock_guard lock(mutex_);
        pending_ = std::move(password);
        havePending_ = true;
    }
    wipe(password);
    busy_ = true;
    wake_.notify_one();
    return true;
}

std::optional<bool> Authenticator::collect() {
    std::uint64_t counter = 0;
    if (read(event_, &counter, sizeof counter) < 0) return std::nullopt;
    const std::lock_guard lock(mutex_);
    if (!answer_) return std::nullopt;
    busy_ = false;
    return std::exchange(answer_, std::nullopt);
}

void Authenticator::work() {
    while (true) {
        std::string password;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || havePending_; });
            if (stopping_) return;
            password = std::move(pending_);
            wipe(pending_);
            havePending_ = false;
        }
        bool right = false;
        Conversation conversation{&password};
        const pam_conv conv = {converse, &conversation};
        pam_handle_t* handle = nullptr;
        // NEWSHELL_PAM_CONFDIR reads the service from another folder than /etc/pam.d. It is
        // there so that the tests can use a service of their own.
        const char* folder = std::getenv("NEWSHELL_PAM_CONFDIR");
        const int started = folder && *folder
                                ? pam_start_confdir(service_.c_str(), user_.c_str(), &conv, folder, &handle)
                                : pam_start(service_.c_str(), user_.c_str(), &conv, &handle);
        if (started == PAM_SUCCESS) {
            right = pam_authenticate(handle, PAM_DISALLOW_NULL_AUTHTOK) == PAM_SUCCESS;
            pam_end(handle, PAM_SUCCESS);
        }
        wipe(password);
        {
            const std::lock_guard lock(mutex_);
            answer_ = right;
        }
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) {}
    }
}
