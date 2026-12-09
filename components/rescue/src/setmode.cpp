// SPDX-License-Identifier: GPL-3.0-or-later
#include "rescue/setmode.hpp"

namespace rescue {
namespace {

bool d1c(int16_t half, uint8_t& out) {
  if (half == kAbsent) {
    out = 0xff;
    return true;
  }
  if (half < 0 || half > 200) return false;  // 0..100 °C
  out = static_cast<uint8_t>(half);
  return true;
}

bool uch(int16_t v, uint8_t& out) {
  if (v == kAbsent) {
    out = 0xff;
    return true;
  }
  if (v < 0 || v > 254) return false;
  out = static_cast<uint8_t>(v);
  return true;
}

}  // namespace

bool encodeSetMode(const SetModeFields& f, uint8_t ign_fill,
                   uint8_t out[kPayloadLen]) {
  if (f.hcmode > 254) return false;
  uint8_t flow = 0, dhw = 0, hwcflow = 0;
  if (!d1c(f.flow_half, flow) || !d1c(f.dhw_half, dhw) ||
      !uch(f.hwcflow, hwcflow))
    return false;
  out[0] = f.hcmode;
  out[1] = flow;
  out[2] = dhw;
  out[3] = hwcflow;
  out[4] = ign_fill;
  out[5] = static_cast<uint8_t>((f.disablehc ? 1 : 0) |
                                (f.disablehwctapping ? 2 : 0) |
                                (f.escboostoff ? 4 : 0));
  out[6] = ign_fill;
  out[7] = static_cast<uint8_t>((f.remote_control_hc_pump ? 1 : 0) |
                                (f.release_backup ? 2 : 0) |
                                (f.release_cooling ? 4 : 0));
  return true;
}

void buildRequest(const uint8_t payload[kPayloadLen],
                  uint8_t out[kRequestLen]) {
  out[0] = kTargetZz;
  out[1] = kPb;
  out[2] = kSb;
  out[3] = kNn;
  out[4] = kId;
  for (size_t i = 0; i < kPayloadLen; ++i) out[5 + i] = payload[i];
}

SetpointError validateRescueSetpoint(const SetModeFields& f) {
  if (f.hcmode != 0) return SetpointError::mode_not_auto;
  if (f.disablehc) return SetpointError::disablehc_set;
  if (f.flow_half == kAbsent) return SetpointError::flow_missing;
  if (f.flow_half < 40 || f.flow_half > 160)
    return SetpointError::flow_out_of_range;
  if (f.dhw_half != kAbsent && (f.dhw_half < 70 || f.dhw_half > 130))
    return SetpointError::dhw_out_of_range;
  if (f.hwcflow != kAbsent) return SetpointError::hwcflow_set;
  if (f.remote_control_hc_pump || f.release_backup || f.release_cooling)
    return SetpointError::reserved_bits_set;
  return SetpointError::ok;
}

const char* toString(SetpointError e) {
  switch (e) {
    case SetpointError::ok: return "ok";
    case SetpointError::mode_not_auto: return "mode_not_auto";
    case SetpointError::disablehc_set: return "disablehc_set";
    case SetpointError::flow_missing: return "flow_missing";
    case SetpointError::flow_out_of_range: return "flow_out_of_range";
    case SetpointError::dhw_out_of_range: return "dhw_out_of_range";
    case SetpointError::hwcflow_set: return "hwcflow_set";
    case SetpointError::reserved_bits_set: return "reserved_bits_set";
  }
  return "?";
}

}  // namespace rescue
