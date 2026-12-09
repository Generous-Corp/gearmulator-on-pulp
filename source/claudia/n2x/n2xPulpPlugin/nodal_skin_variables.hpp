#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pulp_importer_native_nodal {
// Product-owned values; Lua bindings only own subscriptions. No Lua callback runs
// while the store mutex is held. Host-chunk/config persistence is a separate
// seam.
class NodalSkinVariables final {
public:
  using Value = std::variant<int64_t, std::string>;
  using Values = std::map<std::string, Value>;
  using PersistGlobal =
      std::function<bool(const std::string &, const std::optional<Value> &)>;
  enum class Scope { fallback, instance, global };
  struct Event {
    uint64_t sequence = 0;
    std::string name;
    Scope changed = Scope::instance;
    std::optional<Value> scoped, effective;
  };
  struct Mailbox {
    bool all = true;
    std::map<std::string, std::array<size_t, 3>> interests;
    std::vector<Event> events;
    bool overflow = false;
  };
  struct Batch {
    std::vector<Event> events;
    bool overflow = false;
  };
  Values snapshot(Scope scope = Scope::instance) const {
    std::lock_guard lock(mutex_);
    return scope == Scope::global ? globals_ : values_;
  }
  bool restore_instance(Values values) {
    std::lock_guard lock(mutex_);
    values.erase("");
    if (values.size() > std::numeric_limits<uint64_t>::max() - sequence_)
      return false;
    values_ = std::move(values);
    // Source notifies all loaded keys, including unchanged ones, and does not
    // notify removed keys. Missing SKNV chunks must not call this method.
    for (const auto &[name, value] : values_)
      publish(name, Scope::instance);
    return true;
  }
  void configure_globals(Values values, PersistGlobal persist) {
    std::lock_guard lock(mutex_);
    values.erase("");
    globals_ = std::move(values);
    persist_global_ = std::move(persist);
  }
  std::shared_ptr<Mailbox> subscribe(bool all = true) {
    std::lock_guard lock(mutex_);
    auto mailbox = std::make_shared<Mailbox>();
    mailbox->all = all;
    mailboxes_.push_back(mailbox);
    return mailbox;
  }
  uint64_t observe(const std::shared_ptr<Mailbox> &mailbox,
                   const std::string &name, Scope scope) {
    std::lock_guard lock(mutex_);
    ++mailbox->interests[name][static_cast<size_t>(scope)];
    return sequence_;
  }
  void unobserve(const std::shared_ptr<Mailbox> &mailbox,
                 const std::string &name, Scope scope) {
    std::lock_guard lock(mutex_);
    auto found = mailbox->interests.find(name);
    if (found == mailbox->interests.end())
      return;
    auto &counts = found->second;
    auto &count = counts[static_cast<size_t>(scope)];
    if (count)
      --count;
    if (counts[0] == 0 && counts[1] == 0 && counts[2] == 0)
      mailbox->interests.erase(found);
  }
  uint64_t sequence() const {
    std::lock_guard lock(mutex_);
    return sequence_;
  }
  Batch take(const std::shared_ptr<Mailbox> &mailbox) {
    std::lock_guard lock(mutex_);
    Batch batch;
    batch.events.swap(mailbox->events);
    batch.overflow = mailbox->overflow;
    return batch;
  }
  std::optional<Value> get(const std::string &name,
                           Scope scope = Scope::fallback) const {
    std::lock_guard lock(mutex_);
    return read(name, scope);
  }
  bool set(const std::string &name, Value value,
           Scope scope = Scope::instance) {
    if (name.empty())
      return true; // Source silently ignores an empty name.
    std::lock_guard lock(mutex_);
    auto &values = scope == Scope::global ? globals_ : values_;
    const auto old = values.find(name);
    if (old != values.end() && old->second == value)
      return true;
    if (sequence_ == std::numeric_limits<uint64_t>::max())
      return false;
    if (scope == Scope::global && persist_global_ &&
        !persist_global_(name, value))
      return false;
    values.insert_or_assign(name, std::move(value));
    publish(name, scope);
    return true;
  }
  bool remove(const std::string &name, Scope scope = Scope::instance) {
    std::lock_guard lock(mutex_);
    auto &values = scope == Scope::global ? globals_ : values_;
    if (!values.contains(name) ||
        sequence_ == std::numeric_limits<uint64_t>::max())
      return false;
    if (scope == Scope::global && persist_global_ &&
        !persist_global_(name, std::nullopt))
      return false;
    values.erase(name);
    publish(name, scope);
    return true;
  }

private:
  std::optional<Value> read(const std::string &name, Scope scope) const {
    if (scope != Scope::global) {
      const auto found = values_.find(name);
      if (found != values_.end())
        return found->second;
      if (scope == Scope::instance)
        return {};
    }
    const auto found = globals_.find(name);
    return found == globals_.end() ? std::nullopt
                                   : std::optional<Value>(found->second);
  }
  void publish(const std::string &name, Scope scope) {
    const auto sequence = ++sequence_;
    const Event event{sequence, name, scope, read(name, scope),
                      read(name, Scope::fallback)};
    for (auto observer = mailboxes_.begin(); observer != mailboxes_.end();) {
      auto mailbox = observer->lock();
      if (!mailbox) {
        observer = mailboxes_.erase(observer);
        continue;
      }
      ++observer;
      const auto interest = mailbox->interests.find(name);
      if (!mailbox->all &&
          (interest == mailbox->interests.end() ||
           (interest->second[0] == 0 &&
            interest->second[static_cast<size_t>(scope)] == 0)))
        continue;
      if (mailbox->events.size() >= 256)
        mailbox->overflow = true;
      else
        mailbox->events.push_back(event);
    }
  }
  mutable std::mutex mutex_;
  std::map<std::string, Value> values_, globals_;
  std::vector<std::weak_ptr<Mailbox>> mailboxes_;
  uint64_t sequence_ = 0;
  PersistGlobal persist_global_;
};
} // namespace pulp_importer_native_nodal
