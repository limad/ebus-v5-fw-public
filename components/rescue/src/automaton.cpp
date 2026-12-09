// SPDX-License-Identifier: GPL-3.0-or-later
#include "rescue/automaton.hpp"

namespace rescue {
namespace {

constexpr uint64_t kNone = UINT64_MAX;

// Duree ecoulee depuis t, nulle si t est posterieur a now (SYN horodate par
// une autre tache juste apres la lecture de now). Nulle = choix prudent :
// pas de reprise, pas d'envoi, pas d'expiration.
constexpr uint64_t elapsed(uint64_t now, uint64_t t) {
  return now > t ? now - t : 0;
}

int nibbleIndex(uint8_t n) {
  switch (n) {
    case 0x0: return 0;
    case 0x1: return 1;
    case 0x3: return 2;
    case 0x7: return 3;
    case 0xf: return 4;
    default: return -1;
  }
}

}  // namespace

Rescue::Rescue(const Params& params, Random& rng, uint64_t now_ms)
    : params_(params), rng_(rng) {
  for (auto& f : fail_since_) f = kNone;
  last_syn_ = now_ms;
  last_tick_ = now_ms;
  err_window_start_ = now_ms;
  silence(Reason::boot, now_ms);
}

int Rescue::masterIndex(uint8_t addr) const {
  const int hi = nibbleIndex(addr >> 4);
  const int lo = nibbleIndex(addr & 0x0f);
  return (hi < 0 || lo < 0) ? -1 : hi * 5 + lo;
}

void Rescue::set(State s, Reason why, uint64_t now) {
  // DEFAUT est verrouille : on n'en sort que par clearFault().
  if (state_ == State::fault && s != State::fault &&
      why != Reason::fault_cleared)
    return;
  if (s != state_) {
    state_ = s;
    ++transitions_;
  }
  reason_ = why;
  since_ = now;
  if (s == State::listen)
    jitter_ms_ = rng_.next() % (params_.timing.jitter_max_ms + 1);
}

// Retour a l'ecoute ET nouvelle fenetre de silence complete.
void Rescue::silence(Reason why, uint64_t now) {
  capture_since_ = now;
  last_foreign_ = now;
  set(State::listen, why, now);
}

void Rescue::onSyn(uint64_t now_ms) { last_syn_ = now_ms; }

void Rescue::onDetection(const Detection& d, uint64_t now_ms) {
  if (d.seen != Seen::foreign_ok && d.seen != Seen::foreign_failed) return;
  const int idx = masterIndex(d.source);
  if (idx < 0) return;
  const Timing& t = params_.timing;

  if (d.seen == Seen::foreign_ok) {
    fail_since_[idx] = kNone;
    foreign_failing_ = false;
    for (uint64_t f : fail_since_)
      if (f != kNone && elapsed(now_ms, f) >= t.foreign_fail_limit_ms)
        foreign_failing_ = true;
  } else {
    if (fail_since_[idx] == kNone) fail_since_[idx] = now_ms;
    if (elapsed(now_ms, fail_since_[idx]) >= t.foreign_fail_limit_ms) {
      // Un maitre qui ne fait qu'echouer ne bloque pas le secours au-dela
      // de la borne : on l'ignore et on leve l'alerte.
      foreign_failing_ = true;
      return;
    }
  }
  last_foreign_ = now_ms;
  if (state_ == State::active || state_ == State::pause)
    set(State::listen, Reason::foreign_master, now_ms);
}

void Rescue::onProtocolError(uint64_t now_ms) {
  const Timing& t = params_.timing;
  if (elapsed(now_ms, err_window_start_) >= t.error_window_ms) {
    err_window_start_ = now_ms;
    err_count_ = 0;
  }
  if (err_count_ < UINT16_MAX) ++err_count_;
  if (err_count_ > t.error_threshold) silence(Reason::error_rate, now_ms);
}

void Rescue::onSendResult(bool ok, uint64_t now_ms) {
  if (!pending_) return;
  pending_ = false;
  if (!ok) silence(Reason::send_failed, now_ms);
}

void Rescue::onEventsLost(uint64_t now_ms) {
  if (state_ != State::fault) silence(Reason::events_lost, now_ms);
}

Action Rescue::tick(uint64_t now_ms) {
  if (now_ms < last_tick_) {
    // Horloge qui recule : toutes les durees deviendraient fausses (elles
    // sont non signees). On repart d'une fenetre complete, horodatages remis.
    last_tick_ = now_ms;
    last_send_ = now_ms;
    pending_since_ = now_ms;
    if (last_syn_ > now_ms) last_syn_ = 0;  // pas de SYN tant qu'on n'en revoit pas
    for (auto& f : fail_since_) f = kNone;
    err_window_start_ = now_ms;
    err_count_ = 0;
    if (state_ != State::fault) silence(Reason::clock_backwards, now_ms);
    return Action::none;
  }
  last_tick_ = now_ms;
  if (state_ == State::fault) return Action::none;
  const Timing& t = params_.timing;

  if (elapsed(now_ms, last_syn_) > t.syn_timeout_ms) {
    silence(Reason::no_syn, now_ms);
    return Action::none;
  }
  if (pending_ && elapsed(now_ms, pending_since_) > t.send_result_timeout_ms) {
    pending_ = false;
    silence(Reason::send_result_missing, now_ms);
    return Action::none;
  }

  const uint64_t window = windowMs();
  switch (state_) {
    case State::listen:
      if (params_.armed && params_.setpoint_valid &&
          elapsed(now_ms, last_foreign_) >= window &&
          elapsed(now_ms, capture_since_) >= window)
        set(State::active, Reason::takeover, now_ms);
      break;
    case State::active:
      if (elapsed(now_ms, since_) >= t.yield_after_ms)
        set(State::pause, Reason::yield, now_ms);
      break;
    case State::pause:
      if (elapsed(now_ms, since_) >= t.yield_pause_ms)
        set(State::active, Reason::resume, now_ms);
      break;
    case State::fault:
      break;
  }

  if (state_ != State::active || pending_) return Action::none;
  if (sent_once_ && elapsed(now_ms, last_send_) < t.send_period_ms)
    return Action::none;
  sent_once_ = true;
  last_send_ = now_ms;
  if (params_.simulation) return Action::would_send;
  pending_ = true;
  pending_since_ = now_ms;
  return Action::send;
}

void Rescue::setArmed(bool armed, uint64_t now_ms) {
  if (armed == params_.armed) return;
  params_.armed = armed;
  if (armed) {
    silence(Reason::armed, now_ms);  // armement : fenetre complete
  } else if (state_ == State::active || state_ == State::pause) {
    set(State::listen, Reason::disarmed, now_ms);
  }
}

void Rescue::setSetpointValid(bool valid, uint64_t now_ms) {
  params_.setpoint_valid = valid;
  if (!valid && (state_ == State::active || state_ == State::pause))
    set(State::listen, Reason::setpoint_invalid, now_ms);
}

void Rescue::enterFault(uint64_t now_ms) {
  pending_ = false;
  set(State::fault, Reason::fault, now_ms);
}

void Rescue::clearFault(uint64_t now_ms) {
  if (state_ != State::fault) return;
  silence(Reason::fault_cleared, now_ms);
}

const char* toString(State s) {
  switch (s) {
    case State::listen: return "ECOUTE";
    case State::active: return "EMISSION";
    case State::pause: return "PAUSE";
    case State::fault: return "DEFAUT";
  }
  return "?";
}

const char* toString(Reason r) {
  switch (r) {
    case Reason::boot: return "boot";
    case Reason::armed: return "armed";
    case Reason::disarmed: return "disarmed";
    case Reason::setpoint_invalid: return "setpoint_invalid";
    case Reason::foreign_master: return "foreign_master";
    case Reason::no_syn: return "no_syn";
    case Reason::error_rate: return "error_rate";
    case Reason::send_failed: return "send_failed";
    case Reason::send_result_missing: return "send_result_missing";
    case Reason::fault: return "fault";
    case Reason::fault_cleared: return "fault_cleared";
    case Reason::takeover: return "takeover";
    case Reason::yield: return "yield";
    case Reason::resume: return "resume";
    case Reason::events_lost: return "events_lost";
    case Reason::clock_backwards: return "clock_backwards";
  }
  return "?";
}

}  // namespace rescue
