#pragma once

#include <stop_token>
#include <utility>

namespace execution26_test {

struct stop_observation {
  unsigned registrations = 0;
  unsigned retirements = 0;
  std::stop_source *request_during_registration = nullptr;
};

template <class F> class custom_stop_callback;

struct custom_stop_token {
  template <class F> using callback_type = custom_stop_callback<F>;

  explicit custom_stop_token(std::stop_token token,
                             stop_observation *observation = nullptr) noexcept
      : token(std::move(token)), observation(observation) {}

  bool stop_requested() const noexcept { return token.stop_requested(); }
  bool stop_possible() const noexcept { return token.stop_possible(); }
  bool operator==(const custom_stop_token &other) const noexcept {
    return token == other.token;
  }

  std::stop_token token;
  stop_observation *observation;
};

template <class F> class custom_stop_callback {
public:
  custom_stop_callback(custom_stop_token token, F function)
      : retirement_{token.observation},
        callback_(begin_registration(std::move(token)), std::move(function)) {}

private:
  static std::stop_token begin_registration(custom_stop_token token) noexcept {
    if (token.observation != nullptr) {
      ++token.observation->registrations;
      if (auto *source = token.observation->request_during_registration) {
        source->request_stop();
      }
    }

    return std::move(token.token);
  }

  struct retirement {
    stop_observation *observation;

    ~retirement() {
      if (observation != nullptr) {
        ++observation->retirements;
      }
    }
  } retirement_;

  std::stop_callback<F> callback_;
};

struct custom_stop_source {
  custom_stop_source() = default;
  explicit custom_stop_source(std::nostopstate_t state) noexcept
      : source(state) {}

  custom_stop_token get_token() const noexcept {
    return custom_stop_token(source.get_token());
  }
  bool stop_requested() const noexcept { return source.stop_requested(); }
  bool stop_possible() const noexcept { return source.stop_possible(); }
  bool request_stop() noexcept { return source.request_stop(); }

  std::stop_source source;
};

} // namespace execution26_test
