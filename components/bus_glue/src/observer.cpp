// SPDX-License-Identifier: GPL-3.0-or-later
#include "bus_glue/observer.hpp"

namespace glue {
namespace {

using ebus::ProtocolError;

void copyMaster(ebus::ByteView v, Event& ev) {
  const size_t n = v.size() < kMaxMaster ? v.size() : kMaxMaster;
  for (size_t i = 0; i < n; ++i) ev.master[i] = v[i];
  ev.len = static_cast<uint8_t>(n);
}

// Telegramme brut des rappels d'erreur (octets echappes, CRC en fin) :
// desechappe puis verifie le CRC. Faux si inexploitable.
bool rawMaster(ebus::ByteView v, Event& ev) {
  uint8_t buf[kMaxMaster];
  size_t n = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    uint8_t b = v[i];
    if (b == 0xa9) {
      if (i + 1 >= v.size()) return false;
      const uint8_t e = v[++i];
      if (e > 0x01) return false;
      b = e == 0x00 ? 0xa9 : 0xaa;
    }
    if (n >= kMaxMaster) return false;
    buf[n++] = b;
  }
  rescue::Observation obs;
  const rescue::WireStatus st = rescue::parseWire(buf, n, obs);
  if (st != rescue::WireStatus::ack_missing) return false;  // QQ..NN DB CRC
  for (size_t i = 0; i < obs.len; ++i) ev.master[i] = buf[i];
  ev.len = static_cast<uint8_t>(obs.len);
  return true;
}

void copySlave(ebus::ByteView v, Event& ev) {
  const size_t n = v.size() < kMaxSlave ? v.size() : kMaxSlave;
  for (size_t i = 0; i < n; ++i) ev.slave[i] = v[i];
  ev.slave_len = static_cast<uint8_t>(n);
}

bool isActiveError(ProtocolError e) {
  switch (e) {
    case ProtocolError::error_active_master_echo:
    case ProtocolError::error_active_master:
    case ProtocolError::error_active_master_ack:
    case ProtocolError::error_active_slave:
    case ProtocolError::error_active_slave_ack:
    case ProtocolError::arbitration_lost:
    case ProtocolError::total_transfer_timeout:
      return true;
    default:
      return false;
  }
}

}  // namespace

Event fromProtocolInfo(const ebus::ProtocolInfo& info) {
  Event ev;
  ev.session_id = info.session_id;

  if (!info.is_error) {
    if (info.message_type == ebus::MessageType::passive) {
      // Vues deja desechappees, sans CRC.
      ev.observed = true;
      copyMaster(info.master_view, ev);
      copySlave(info.slave_view, ev);
    }
    if (info.message_type == ebus::MessageType::active) {
      ev.kind = Event::Kind::own_result;
      ev.outcome = rescue::Outcome::ok;
    } else if (info.message_type == ebus::MessageType::passive &&
               info.telegram_type != ebus::TelegramType::broadcast) {
      // Succes : maitre acquitte (et partie esclave complete). La vue est
      // deja desechappee, sans CRC.
      ev.kind = Event::Kind::telegram;
      ev.outcome = rescue::Outcome::ok;
    }
    return ev;
  }

  if (info.level != ebus::LogLevel::error) return ev;  // diagnostics info

  if (info.message_type == ebus::MessageType::active ||
      isActiveError(info.protocol_error)) {
    ev.kind = Event::Kind::own_result;
    ev.outcome = rescue::Outcome::failed;
    ev.counts_as_error = true;
    return ev;
  }

  ev.counts_as_error = true;
  ev.perr = static_cast<uint8_t>(info.protocol_error);
  switch (info.protocol_error) {
    case ProtocolError::error_passive_master_ack:
      // Maitre complet, CRC valide, mais ni ACK ni reprise acquittee.
      if (rawMaster(info.master_view, ev)) {
        ev.kind = Event::Kind::telegram;
        ev.outcome = rescue::Outcome::failed;
        return ev;
      }
      break;
    case ProtocolError::error_passive_slave:
    case ProtocolError::error_passive_slave_ack:
      // La chaudiere a acquitte la partie maitre : l'ordre est passe.
      if (rawMaster(info.master_view, ev)) {
        ev.kind = Event::Kind::telegram;
        ev.outcome = rescue::Outcome::ok;
        return ev;
      }
      break;
    default:
      break;
  }
  ev.kind = Event::Kind::protocol_error;
  ev.len = 0;
  return ev;
}

rescue::Detection apply(const Event& ev, rescue::Rescue& r, uint8_t own,
                        uint64_t now_ms) {
  rescue::Detection d;
  if (ev.counts_as_error) r.onProtocolError(now_ms);
  switch (ev.kind) {
    case Event::Kind::telegram: {
      rescue::Observation obs;
      obs.master = ev.master;
      obs.len = ev.len;
      obs.outcome = ev.outcome;
      d = rescue::detect(obs, own);
      r.onDetection(d, now_ms);
      break;
    }
    case Event::Kind::own_result:
      r.onSendResult(ev.outcome == rescue::Outcome::ok, now_ms);
      break;
    default:
      break;
  }
  return d;
}

}  // namespace glue
