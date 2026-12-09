// SPDX-License-Identifier: GPL-3.0-or-later
// Automate du module de secours (conception §4), transpose du modele Python
// docs/secours_pizero/ebus_rescue.py. C++ pur et deterministe : le temps
// (ms, uint64_t) et l'alea sont fournis par l'appelant, l'armement et la
// validite de la consigne sont des parametres. Aucune allocation.
#pragma once

#include <cstdint>

#include "rescue/detector.hpp"

namespace rescue {

struct Timing {
  uint32_t send_period_ms = 9000;
  uint32_t takeover_ms = 300000;          // silence avant prise de relais
  uint32_t jitter_max_ms = 60000;         // + alea 0..60 s
  uint32_t yield_after_ms = 600000;       // emission avant pause
  uint32_t yield_pause_ms = 240000;       // pause laissee au regulateur PHP
  uint32_t syn_timeout_ms = 1000;         // plus de SYN : doute
  uint32_t foreign_fail_limit_ms = 600000;  // echecs etrangers comptes au plus
  uint32_t send_result_timeout_ms = 2000;   // envoi sans resultat : doute
  uint32_t error_window_ms = 60000;
  uint16_t error_threshold = 30;  // erreurs de protocole par fenetre
};

enum class State : uint8_t { listen, active, pause, fault };

enum class Action : uint8_t { none, send, would_send };

enum class Reason : uint8_t {
  boot,
  armed,
  disarmed,
  setpoint_invalid,
  foreign_master,
  no_syn,
  error_rate,
  send_failed,
  send_result_missing,
  fault,
  fault_cleared,
  takeover,
  yield,
  resume,
  events_lost,      // file d'evenements pleine : une trame B510 a pu manquer
  clock_backwards,  // horloge monotone qui recule
};

class Random {
 public:
  virtual ~Random() = default;
  virtual uint32_t next() = 0;
};

struct Params {
  uint8_t own = 0x37;
  bool armed = false;
  bool setpoint_valid = false;
  bool simulation = true;  // par defaut : journaliser, ne pas emettre
  Timing timing{};
};

class Rescue {
 public:
  // Construction = demarrage : fenetre d'ecoute complete avant toute emission.
  Rescue(const Params& params, Random& rng, uint64_t now_ms);

  void onSyn(uint64_t now_ms);
  void onDetection(const Detection& d, uint64_t now_ms);
  void onProtocolError(uint64_t now_ms);
  void onSendResult(bool ok, uint64_t now_ms);
  // Des evenements du bus ont ete perdus (file pleine) : silence complet,
  // on ne peut pas savoir si un autre maitre a ecrit B510.
  void onEventsLost(uint64_t now_ms);

  // A appeler regulierement (≤ 1 s). Retourne send quand la trame doit
  // partir (le resultat revient par onSendResult), would_send en simulation.
  Action tick(uint64_t now_ms);

  void setArmed(bool armed, uint64_t now_ms);
  void setSetpointValid(bool valid, uint64_t now_ms);
  void setSimulation(bool simulation) { params_.simulation = simulation; }
  void enterFault(uint64_t now_ms);  // verrouille (defaut TX...)
  void clearFault(uint64_t now_ms);  // intervention

  State state() const { return state_; }
  Reason lastReason() const { return reason_; }
  bool foreignFailing() const { return foreign_failing_; }
  bool armed() const { return params_.armed; }
  uint32_t windowMs() const { return params_.timing.takeover_ms + jitter_ms_; }
  uint32_t transitions() const { return transitions_; }

 private:
  void set(State s, Reason why, uint64_t now);
  void silence(Reason why, uint64_t now);
  int masterIndex(uint8_t addr) const;

  Params params_;
  Random& rng_;
  State state_ = State::listen;
  Reason reason_ = Reason::boot;
  uint32_t jitter_ms_ = 0;
  uint64_t capture_since_ = 0;  // debut de la capture fiable
  uint64_t last_foreign_ = 0;   // dernier maitre actif vu
  uint64_t since_ = 0;          // entree dans l'etat courant
  uint64_t last_syn_ = 0;
  uint64_t last_tick_ = 0;
  uint64_t last_send_ = 0;
  bool sent_once_ = false;
  bool pending_ = false;
  uint64_t pending_since_ = 0;
  uint64_t err_window_start_ = 0;
  uint16_t err_count_ = 0;
  bool foreign_failing_ = false;
  uint32_t transitions_ = 0;
  // Debut des echecs consecutifs par maitre (25 adresses), 0 = aucun.
  uint64_t fail_since_[25] = {};
};

const char* toString(State s);
const char* toString(Reason r);

}  // namespace rescue
