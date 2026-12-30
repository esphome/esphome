#include "pd.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::fusb302b {

ESPHOME_LOG_TAG(TAG, "fusb302b.pd");

static constexpr uint32_t AMS_TIMEOUT_MS = 2000;
// tSinkRequest: delay before repeating a request that the source answered with Wait
static constexpr uint32_t SINK_REQUEST_MS = 100;
static constexpr uint8_t MAX_WAIT_RETRIES = 10;
#ifdef USE_FUSB302B_PPS
// A PPS source drops the contract after tPPSTimeout (12-15 s) without a request; the sink must send one at least every
// tPPSRequest (10 s). The idle PHY task wakes up when it is due, so it goes out after 8 s, leaving 2 s for a source
// that is not ready to receive it.
static constexpr uint32_t PPS_KEEPALIVE_MS = 8000;
// Delay before repeating a keepalive that the source did not answer
static constexpr uint32_t PPS_KEEPALIVE_RETRY_MS = 1000;
#endif

// USB PD 6.4.1.3.1 Sink Fixed Supply Power Data Object flags; only the first (5 V) object carries them
static constexpr uint32_t SINK_PDO_HIGHER_CAPABILITY = 1u << 28;
static constexpr uint32_t SINK_PDO_USB_COMMS_CAPABLE = 1u << 26;
// Operational current advertised for every sink object: 3 A (300 x 10 mA)
static constexpr uint16_t SINK_PDO_CURRENT = 300;
// USB PD 6.4.2 Request Data Object: no USB suspend (bit 24), USB communications capable (bit 25)
static constexpr uint32_t RDO_FLAGS = (1u << 24) | (1u << 25);
#ifdef USE_FUSB302B_PPS
// Fixed supply voltages that sources offer, in 100 mV units
static constexpr uint16_t FIXED_SUPPLY_VOLTAGES[] = {50, 90, 120, 150, 200};
#endif

#ifdef USE_FUSB302B_SOURCE_INFO
static constexpr uint32_t SOURCE_LOSS_WINDOW_MS = 5000;
// USB PD 6.4.1.2.4.1 PPS APDO, PPS Power Limited: the maximum voltage and current may not be available together
static constexpr uint32_t PPS_POWER_LIMITED = 1u << 27;
static constexpr uint8_t GET_SOURCE_CAP_EXTENDED = 0x11;
static constexpr uint8_t SOURCE_CAP_EXTENDED = 0x01;
static constexpr uint8_t GET_MANUFACTURER_INFO = 0x06;
static constexpr uint8_t MANUFACTURER_INFO = 0x07;

struct SourceOffer {
  uint32_t min_mv{0};
  uint32_t max_mv{0};
  uint32_t max_ma{0};
  uint32_t max_uw{0};
  PdPdoType type;
  bool pps{false};
};

static SourceOffer parse_source_offer(uint32_t pdo) {
  SourceOffer offer{};
  offer.type = static_cast<PdPdoType>(pdo >> 30);
  if (offer.type == PD_PDO_TYPE_FIXED_SUPPLY) {
    offer.min_mv = offer.max_mv = ((pdo >> 10) & 0x3FF) * 50;
    offer.max_ma = (pdo & 0x3FF) * 10;
  } else if (offer.type == PD_PDO_TYPE_VARIABLE_SUPPLY || offer.type == PD_PDO_TYPE_BATTERY) {
    offer.min_mv = ((pdo >> 10) & 0x3FF) * 50;
    offer.max_mv = ((pdo >> 20) & 0x3FF) * 50;
    if (offer.type == PD_PDO_TYPE_BATTERY) {
      offer.max_uw = (pdo & 0x3FF) * 250000;
    } else {
      offer.max_ma = (pdo & 0x3FF) * 10;
    }
  } else if (((pdo >> 28) & 3) == 0) {
    offer.pps = true;
    offer.min_mv = ((pdo >> 8) & 0xFF) * 100;
    offer.max_mv = ((pdo >> 17) & 0xFF) * 100;
    offer.max_ma = (pdo & 0x7F) * 50;
  }
  // The power limit of the source is not part of the offer, so the power of a limited PPS offer stays unknown (0)
  if (offer.type != PD_PDO_TYPE_BATTERY && !(offer.pps && (pdo & PPS_POWER_LIMITED)))
    offer.max_uw = offer.max_mv * offer.max_ma;
  return offer;
}

// USB PD 6.4.1.2.3: only the type, voltage and current of a fixed supply are the offer, not its flags and peak current
static uint32_t offer_bits(uint32_t pdo) { return (pdo >> 30) == PD_PDO_TYPE_FIXED_SUPPLY ? pdo & 0xC00FFFFF : pdo; }

bool SourceCapabilities::operator==(const SourceCapabilities &other) const {
  // A revision change alone does not change the offer.
  if (this->count != other.count)
    return false;
  for (uint8_t i = 0; i < this->count; i++) {
    if (offer_bits(this->objects[i]) != offer_bits(other.objects[i]))
      return false;
  }
  return true;
}

SourceCapabilityMaxima source_capability_maxima(const SourceCapabilities &caps) {
  SourceCapabilityMaxima maxima;
  for (uint8_t i = 0; i < caps.count; i++) {
    const auto offer = parse_source_offer(caps.objects[i]);
    maxima.voltage = std::max(maxima.voltage, offer.max_mv / 1000.0f);
    maxima.current = std::max(maxima.current, offer.max_ma / 1000.0f);
    maxima.power = std::max(maxima.power, offer.max_uw / 1000000.0f);
  }
  return maxima;
}

template<typename... Args>
static void append_text(char *buffer, size_t size, size_t &pos, const char *format, Args... args) {
  if (pos >= size)
    return;
  const int written = snprintf(buffer + pos, size - pos, format, args...);
  if (written > 0)
    pos += std::min<size_t>(written, size - pos - 1);
}

static void append_text(char *buffer, size_t size, size_t &pos, const char *text) {
  append_text(buffer, size, pos, "%s", text);
}

static void format_number(uint32_t value, uint32_t scale, char *buffer, size_t size) {
  const int decimals = scale == 1000 ? 3 : 6;
  snprintf(buffer, size, "%lu.%0*lu", static_cast<unsigned long>(value / scale), decimals,
           static_cast<unsigned long>(value % scale));
  size_t end = strlen(buffer);
  while (end > 0 && buffer[end - 1] == '0')
    buffer[--end] = '\0';
  if (end > 0 && buffer[end - 1] == '.')
    buffer[end - 1] = '\0';
}

void format_source_capabilities(const SourceCapabilities &caps, char *buffer, size_t size) {
  if (size == 0)
    return;
  buffer[0] = '\0';
  size_t pos = 0;
  for (uint8_t i = 0; i < caps.count; i++) {
    const auto offer = parse_source_offer(caps.objects[i]);
    char min_v[16], max_v[16], amount[16];
    format_number(offer.min_mv, 1000, min_v, sizeof(min_v));
    format_number(offer.max_mv, 1000, max_v, sizeof(max_v));
    format_number(offer.type == PD_PDO_TYPE_BATTERY ? offer.max_uw / 1000 : offer.max_ma, 1000, amount, sizeof(amount));
    append_text(buffer, size, pos, "%s", i == 0 ? "" : ", ");
    if (offer.type == PD_PDO_TYPE_FIXED_SUPPLY) {
      append_text(buffer, size, pos, "%sV %sA", max_v, amount);
    } else if (offer.type == PD_PDO_TYPE_AUGMENTED && !offer.pps) {
      append_text(buffer, size, pos, "APDO");
    } else {
      append_text(buffer, size, pos, "%s %s-%sV %s%s",
                  offer.pps ? "PPS" : (offer.type == PD_PDO_TYPE_BATTERY ? "BAT" : "VAR"), min_v, max_v, amount,
                  offer.type == PD_PDO_TYPE_BATTERY ? "W" : "A");
    }
  }
}

void format_charger(const SourceInfo &info, char *buffer, size_t size) {
  if (size == 0)
    return;
  size = std::min<size_t>(size, 256);
  buffer[0] = '\0';
  size_t pos = 0;
  const bool caps_known = info.caps_current && info.caps.count != 0;
  if (!info.connected || (info.pd_timeout && !caps_known)) {
    append_text(buffer, size, pos, "%s", info.connected ? "USB-C, no PD" : "Detached");
    return;
  }
  if (!info.explicit_contract && !info.pd_timeout)
    return;
  if (info.manufacturer_valid && info.manufacturer[0] != '\0')
    append_text(buffer, size, pos, "%s, ", info.manufacturer);
  const uint16_t extended_vid = info.extended[0] | (info.extended[1] << 8);
  const bool use_extended_id = info.extended_valid && extended_vid != 0xFFFF;
  if (use_extended_id || info.manufacturer_valid) {
    const uint16_t vid = use_extended_id ? extended_vid : info.manufacturer_vid;
    const uint16_t pid = use_extended_id ? info.extended[2] | (info.extended[3] << 8) : info.manufacturer_pid;
    append_text(buffer, size, pos, "VID 0x%04X PID 0x%04X, ", vid, pid);
  }
  append_text(buffer, size, pos, "PD %u.0", std::min(info.caps.revision, PD_SPEC_REV_3) + 1);
  uint32_t power = 0;
  for (uint8_t i = 0; i < info.caps.count; i++)
    power = std::max(power, parse_source_offer(info.caps.objects[i]).max_uw);
  if (info.extended_valid && info.extended[23] != 0)
    power = static_cast<uint32_t>(info.extended[23]) * 1000000;
  if (power != 0) {
    char watts[24];
    format_number(power, 1000000, watts, sizeof(watts));
    append_text(buffer, size, pos, ", %sW", watts);
  }
  if (info.extended_valid)
    append_text(buffer, size, pos, ", FW %u HW %u", info.extended[8], info.extended[9]);
  if (info.caps.count != 0 && (info.caps.objects[0] >> 30) == PD_PDO_TYPE_FIXED_SUPPLY) {
    const uint32_t flags = info.caps.objects[0];
    if (flags & (1u << 27))
      append_text(buffer, size, pos, ", unconstrained power");
    if (flags & (1u << 26))
      append_text(buffer, size, pos, ", USB data");
    if (flags & (1u << 29))
      append_text(buffer, size, pos, ", dual role power");
    if (flags & (1u << 25))
      append_text(buffer, size, pos, ", dual role data");
    if (flags & (1u << 24))
      append_text(buffer, size, pos, ", unchunked messages");
    if (flags & (1u << 23))
      append_text(buffer, size, pos, ", EPR");
  }
  if (info.extended_valid && (info.extended[21] & (1u << 0)))
    append_text(buffer, size, pos, ", external supply");
  if (info.extended_valid && (info.extended[21] & (1u << 2)))
    append_text(buffer, size, pos, ", internal battery");
}

PROGMEM_STRING_TABLE(PowerSharingStrings, "unknown", "seamless", "interrupts power");

ProgmemStr power_sharing_name(PowerSharing sharing) {
  return PowerSharingStrings::get_progmem_str(sharing, PowerSharing::POWER_SHARING_UNKNOWN);
}

uint16_t make_extended_header(uint16_t size) { return 0x8000 | (size & 0x1FF); }

bool parse_extended_data(const PdMsg &msg, uint8_t *data, size_t capacity, size_t &size) {
  size = 0;
  if (!msg.extended || msg.num_of_obj == 0 || msg.num_of_obj > PD_MAX_NUM_DATA_OBJECTS)
    return false;
  const uint16_t header = msg.data_objects[0] & 0xFFFF;
  const size_t length = header & 0x1FF;
  // Only chunk zero is supported, with the whole data block in this message.
  if ((header & 0x7C00) != 0 || length > capacity || length > msg.num_of_obj * 4u - 2)
    return false;
  for (size_t i = 0; i < length; i++) {
    const size_t offset = i + 2;
    data[i] = (msg.data_objects[offset / 4] >> ((offset % 4) * 8)) & 0xFF;
  }
  size = length;
  return true;
}

void PowerDelivery::update_source_info_state_(PdState state) {
  const bool attachment_unknown = state == PdState::PD_STATE_ERROR;
  if (attachment_unknown) {
    this->source_loss_pending_ = false;
    this->pending_power_sharing_ = PowerSharing::POWER_SHARING_UNKNOWN;
    this->source_info_.caps = {};
    this->source_info_.caps_current = false;
    this->source_info_.power_sharing = PowerSharing::POWER_SHARING_UNKNOWN;
  }
  this->check_source_info_();
  const bool connected = is_connected_state(state);
  const bool explicit_contract = state == PdState::PD_STATE_EXPLICIT_CONTRACT ||
                                 (state == PdState::PD_STATE_TRANSITION && this->source_info_.explicit_contract);
  const bool pd_timeout = state == PdState::PD_STATE_PD_TIMEOUT;
  const bool change_complete = this->pending_power_sharing_ != PowerSharing::POWER_SHARING_UNKNOWN &&
                               (state == PdState::PD_STATE_EXPLICIT_CONTRACT || pd_timeout);
  if (this->source_info_.connected == connected && this->source_info_.explicit_contract == explicit_contract &&
      this->source_info_.pd_timeout == pd_timeout && !change_complete && !attachment_unknown)
    return;
  this->source_info_.connected = connected;
  this->source_info_.explicit_contract = explicit_contract;
  this->source_info_.pd_timeout = pd_timeout;
  if (change_complete) {
    // Publish the change only when the charger description is ready too.
    this->source_info_.power_sharing = this->pending_power_sharing_;
    this->source_info_.changes++;
    this->pending_power_sharing_ = PowerSharing::POWER_SHARING_UNKNOWN;
    this->source_loss_pending_ = false;
  }
  this->on_source_info_changed();
}

void PowerDelivery::source_power_lost_() {
  // An offer change interrupted before completion still counts after power returns.
  if (this->pending_power_sharing_ != PowerSharing::POWER_SHARING_UNKNOWN)
    this->pending_power_sharing_ = PowerSharing::POWER_SHARING_INTERRUPTS_POWER;
  if (!this->source_loss_pending_) {
    this->source_loss_ms_ = millis();
    this->source_loss_explicit_ = this->source_info_.explicit_contract;
    this->source_loss_pending_ = true;
  }
}

void PowerDelivery::check_source_info_() {
  if (!this->source_loss_pending_ || millis() - this->source_loss_ms_ <= SOURCE_LOSS_WINDOW_MS)
    return;
  this->source_loss_pending_ = false;
  this->pending_power_sharing_ = PowerSharing::POWER_SHARING_UNKNOWN;
  this->source_info_.caps = {};
  this->source_info_.caps_current = false;
  this->source_info_.power_sharing = PowerSharing::POWER_SHARING_UNKNOWN;
  this->on_source_info_changed();
}

void PowerDelivery::store_source_capabilities_(const PdMsg &msg) {
  this->check_source_info_();
  SourceCapabilities caps;
  caps.count = std::min(msg.num_of_obj, PD_MAX_NUM_DATA_OBJECTS);
  caps.revision = msg.spec_rev;
  memcpy(caps.objects, msg.data_objects, caps.count * sizeof(uint32_t));
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char buffer[PD_MAX_NUM_DATA_OBJECTS * 9]{};
  for (size_t i = 0; i < caps.count; i++) {
    const uint32_t object = convert_big_endian(caps.objects[i]);
    if (i != 0)
      buffer[i * 9 - 1] = ' ';
    format_hex_pretty_to(buffer + i * 9, sizeof(buffer) - i * 9, reinterpret_cast<const uint8_t *>(&object),
                         sizeof(object), '\0');
  }
  ESP_LOGV(TAG, "Source capabilities: %s", buffer);
#endif
  if (this->source_info_.caps.count != 0 && !(caps == this->source_info_.caps)) {
    if (this->source_loss_pending_ && this->source_loss_explicit_) {
      this->pending_power_sharing_ = PowerSharing::POWER_SHARING_INTERRUPTS_POWER;
      ESP_LOGD(TAG, "Changed source capabilities %lu ms after power loss",
               static_cast<unsigned long>(millis() - this->source_loss_ms_));
    } else if (!this->source_loss_pending_ && this->source_info_.explicit_contract) {
      // Also during a transition to another voltage, which keeps the power on
      this->pending_power_sharing_ = PowerSharing::POWER_SHARING_SEAMLESS;
    }
  }
  // Capabilities end the loss window; a pending change can complete after its deadline.
  this->source_loss_pending_ = false;
  this->source_info_.caps = caps;
  this->source_info_.caps_current = true;
  this->on_source_info_changed();
}

bool PowerDelivery::source_info_query_active_() const {
  return this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP_SENT ||
         this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_MANUFACTURER_SENT;
}

void PowerDelivery::finish_source_info_query_() {
  this->set_ams_(false);
  this->source_info_query_ = this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP_SENT
                                 ? SourceInfoQuery::SOURCE_INFO_QUERY_MANUFACTURER
                                 : SourceInfoQuery::SOURCE_INFO_QUERY_DONE;
}

void PowerDelivery::skip_source_info_queries_() {
  if (!this->source_info_query_active_())
    return;
  const bool source_cap = this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP_SENT;
  // An interrupted query gets one more chance after the next contract.
  if ((source_cap ? this->source_cap_query_attempts_ : this->manufacturer_query_attempts_) < 2) {
    this->set_ams_(false);
    this->source_info_query_ =
        source_cap ? SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP : SourceInfoQuery::SOURCE_INFO_QUERY_MANUFACTURER;
  } else {
    this->finish_source_info_query_();
  }
}

void PowerDelivery::check_source_info_queries_() {
  if (!this->query_source_info_ || this->state_ != PdState::PD_STATE_EXPLICIT_CONTRACT ||
      this->spec_revision_ != PD_SPEC_REV_3 || this->retry_request_pending_ || this->check_ams_())
    return;
  if (this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_DONE)
    return;
#ifdef USE_FUSB302B_PPS
  if (this->pps_keepalive_due_within_(1000))
    return;
#endif
  if (!this->can_start_ams_())
    return;
  PdMsg msg = this->make_control_msg_(static_cast<PdControlMsgType>(GET_SOURCE_CAP_EXTENDED));
  if (this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP) {
    this->source_cap_query_attempts_++;
    this->source_info_query_ = SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP_SENT;
  } else {
    this->manufacturer_query_attempts_++;
    msg.type = GET_MANUFACTURER_INFO;
    msg.extended = true;
    msg.num_of_obj = 1;
    // Manufacturer target zero (port), reference zero.
    msg.data_objects[0] = make_extended_header(2);
    this->source_info_query_ = SourceInfoQuery::SOURCE_INFO_QUERY_MANUFACTURER_SENT;
  }
  this->set_ams_(true);
  if (!this->send_message(msg)) {
    ESP_LOGD(TAG, "Source information query could not be sent");
    this->finish_source_info_query_();
  }
}

bool PowerDelivery::handle_source_info_message_(const PdMsg &msg) {
  if (!msg.extended || !this->source_info_query_active_() || !this->check_ams_())
    return false;
  const bool source_cap = this->source_info_query_ == SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP_SENT;
  if (msg.type != (source_cap ? SOURCE_CAP_EXTENDED : MANUFACTURER_INFO))
    return false;
  uint8_t data[26];
  size_t size;
  if (!parse_extended_data(msg, data, sizeof(data), size)) {
    ESP_LOGD(TAG, "Ignoring incomplete source information");
    return true;
  }
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char buffer[format_hex_pretty_size(sizeof(data))];
  ESP_LOGV(TAG, "%s: %s",
           source_cap ? LOG_STR_LITERAL("Source capabilities extended") : LOG_STR_LITERAL("Manufacturer info"),
           format_hex_pretty_to(buffer, data, size, ' '));
#endif
  if (source_cap ? size < 24 || size > 25 : size < 4) {
    ESP_LOGD(TAG, "Ignoring incomplete source information");
    return true;
  }
  if (source_cap) {
    memcpy(this->source_info_.extended, data, size);
    this->source_info_.extended_valid = true;
  } else {
    const uint16_t vid = data[0] | (data[1] << 8);
    char name[23]{};
    for (size_t i = 4; i < size && data[i] != 0; i++)
      name[i - 4] = data[i] >= 32 && data[i] <= 126 ? data[i] : '?';
    if (vid != 0xFFFF && strcmp(name, "Not Supported") != 0) {
      this->source_info_.manufacturer_vid = vid;
      this->source_info_.manufacturer_pid = data[2] | (data[3] << 8);
      memcpy(this->source_info_.manufacturer, name, sizeof(name));
      this->source_info_.manufacturer_valid = true;
    }
  }
  this->finish_source_info_query_();
  this->on_source_info_changed();
  return true;
}
#endif

// USB PD 6.4.1.2.3 Source Fixed Supply Power Data Object; other PDO types only report their type
static PdContract parse_pdo(uint32_t pdo) {
  PdContract info{};
  info.type = static_cast<PdPdoType>(pdo >> 30);
  if (info.type == PD_PDO_TYPE_FIXED_SUPPLY) {
    info.max_v = (pdo >> 10) & 0x3FF;
    info.max_i = pdo & 0x3FF;
  }
  return info;
}

// USB PD 6.4.1.3.1 Sink Fixed Supply Power Data Object; voltage in 50 mV units, current in 10 mA units
static constexpr uint32_t sink_fixed_pdo(uint16_t voltage, uint16_t current) {
  return (static_cast<uint32_t>(PD_PDO_TYPE_FIXED_SUPPLY) << 30) | (static_cast<uint32_t>(voltage & 0x3FF) << 10) |
         (current & 0x3FF);
}

#ifdef USE_FUSB302B_PPS
// USB PD 6.4.1.3.4.1 Sink SPR Programmable Power Supply APDO; voltages in 100 mV units, current in 50 mA units
static constexpr uint32_t sink_pps_apdo(uint16_t min_v, uint16_t max_v, uint16_t current) {
  return (static_cast<uint32_t>(PD_PDO_TYPE_AUGMENTED) << 30) | (static_cast<uint32_t>(max_v & 0xFF) << 17) |
         (static_cast<uint32_t>(min_v & 0xFF) << 8) | (current & 0x7F);
}

// USB PD 6.4.1.2.4.1 SPR Programmable Power Supply APDO (bits 29:28 = 0) whose range contains `voltage` (100 mV
// units); other augmented types are skipped.
static bool pps_apdo_covers(uint32_t pdo, uint16_t voltage) {
  return (pdo >> 30) == PD_PDO_TYPE_AUGMENTED && ((pdo >> 28) & 0x3) == 0 && ((pdo >> 8) & 0xFF) <= voltage &&
         voltage <= ((pdo >> 17) & 0xFF);
}

static bool is_fixed_supply_voltage(uint16_t voltage) {
  for (uint16_t fixed : FIXED_SUPPLY_VOLTAGES) {
    if (fixed == voltage)
      return true;
  }
  return false;
}
#endif

void PdMsg::set_header(uint16_t header) {
  this->type = header & 0x1F;
  this->spec_rev = static_cast<PdSpecRevision>((header >> 6) & 0x3);
  this->id = (header >> 9) & 0x7;
  this->num_of_obj = (header >> 12) & 0x7;
  this->extended = (header >> 15) & 0x1;
}

uint16_t PdMsg::get_coded_header() const {
  // Data role UFP (bit 5 = 0), power role sink (bit 8 = 0)
  return static_cast<uint16_t>(this->type & 0x1F) | (static_cast<uint16_t>(this->spec_rev) << 6) |
         (static_cast<uint16_t>(this->id & 0x7) << 9) | (static_cast<uint16_t>(this->num_of_obj & 0x7) << 12) |
         (static_cast<uint16_t>(this->extended) << 15);
}

PdMsg PowerDelivery::make_control_msg_(PdControlMsgType type) const {
  PdMsg msg;
  msg.type = type;
  msg.spec_rev = this->spec_revision_;
  msg.id = this->msg_counter_ % 8;
  return msg;
}

PdMsg PowerDelivery::make_data_msg_(PdDataMsgType type, const uint32_t *objects, uint8_t len) const {
  PdMsg msg;
  msg.type = type;
  msg.spec_rev = this->spec_revision_;
  msg.id = this->msg_counter_ % 8;
  msg.num_of_obj = len;
  memcpy(msg.data_objects, objects, len * sizeof(uint32_t));
  return msg;
}

void PowerDelivery::reset_protocol_(bool reset_revision) {
  if (reset_revision) {
#ifdef USE_FUSB302B_SOURCE_INFO
    if (!this->source_loss_pending_)
      this->pending_power_sharing_ = PowerSharing::POWER_SHARING_UNKNOWN;
    this->source_info_.extended_valid = false;
    this->source_info_.manufacturer_valid = false;
    this->source_info_.caps_current = false;
    memset(this->source_info_.extended, 0, sizeof(this->source_info_.extended));
    memset(this->source_info_.manufacturer, 0, sizeof(this->source_info_.manufacturer));
    this->source_info_query_ = SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP;
    this->source_cap_query_attempts_ = 0;
    this->manufacturer_query_attempts_ = 0;
    // State flags and notification follow in set_state_().
#endif
    this->spec_revision_ = PD_SPEC_REV_3;
    this->revision_from_source_ = false;
  }
  this->last_received_msg_id_ = 255;
  this->msg_counter_ = 0;
  this->active_ams_ = false;
  this->ps_rdy_expected_ = false;
  this->retry_request_pending_ = false;
  this->wait_retries_ = 0;
#ifdef USE_FUSB302B_SOURCE_INFO
  if (!reset_revision)
    this->skip_source_info_queries_();
#endif
#ifdef USE_FUSB302B_PPS
  this->keepalive_active_ = false;
  this->keepalive_failure_reported_ = false;
  this->fallback_rdo_ = 0;
#endif
}

void PowerDelivery::set_state_(PdState state) {
  const bool state_changed = this->state_.exchange(state) != state;
#ifdef USE_FUSB302B_SOURCE_INFO
  // Wakes the main loop, so the new state is stored first
  this->update_source_info_state_(state);
#endif
  if (state_changed)
    this->on_state_changed();
}

void PowerDelivery::set_contract_(const PdContract &contract) {
  this->accepted_contract_ = contract;
  const uint32_t packed = PackedContract::from(contract).value;
  if (this->contract_.exchange(packed) != packed)
    this->on_state_changed();
}

void PowerDelivery::clear_contract_() {
  this->accepted_contract_ = {};
  if (this->contract_.exchange(0) != 0)
    this->on_state_changed();
}

void PowerDelivery::set_state_and_contract_(PdState state, const PdContract &contract) {
  this->accepted_contract_ = contract;
  const uint32_t packed = PackedContract::from(contract).value;
  // The contract is stored first, so a reader that sees the new state also sees the new contract
  const bool contract_changed = this->contract_.exchange(packed) != packed;
  const bool state_changed = this->state_.exchange(state) != state;
#ifdef USE_FUSB302B_SOURCE_INFO
  // Wakes the main loop, so the new contract and state are stored first
  this->update_source_info_state_(state);
#endif
  if (contract_changed || state_changed)
    this->on_state_changed();
}

void PowerDelivery::set_ams_(bool active) {
  this->active_ams_ = active;
  // A new sequence has no accepted request yet, and an ended one can no longer complete
  this->ps_rdy_expected_ = false;
  if (active)
    this->ams_start_ = millis();
}

bool PowerDelivery::check_ams_() {
  if (this->active_ams_ && millis() - this->ams_start_ > AMS_TIMEOUT_MS) {
#ifdef USE_FUSB302B_SOURCE_INFO
    if (this->source_info_query_active_()) {
      ESP_LOGD(TAG, "Source information query timed out");
      this->finish_source_info_query_();
      return false;
    }
#endif
    this->set_ams_(false);
#ifdef USE_FUSB302B_PPS
    if (this->keepalive_active_) {
      this->keepalive_failed_();
      return false;
    }
#endif
    // Every sequence carries a request. In TRANSITION, check_transition_timeout_() handles the missing PS_RDY.
    if (this->state_ != PdState::PD_STATE_TRANSITION) {
      ESP_LOGW(TAG, "Source did not complete the request in time");
      this->request_failed_();
    }
  }
  return this->active_ams_;
}

void PowerDelivery::check_request_retry_() {
  if (!this->retry_request_pending_ || millis() - this->wait_received_ms_ < SINK_REQUEST_MS)
    return;
  // Checked first, since sink_tx_ok() may end the protocol on a chip error. The 5 V request that replaces a dropped PPS
  // contract is never given up this way: the source would otherwise have to end the contract on its own.
  if (this->uses_sink_tx_ok_() && millis() - this->wait_received_ms_ > AMS_TIMEOUT_MS && !this->fallback_pending_()) {
    ESP_LOGW(TAG, "Source did not allow repeating the request in time");
    this->retry_request_pending_ = false;
    this->repeat_failed_();
    return;
  }
  if (!this->can_start_ams_())
    return;
  if (this->send_request_()) {
    this->retry_request_pending_ = false;
  } else if (this->wait_retries_ < MAX_WAIT_RETRIES) {
    // Try again after another tSinkRequest; failed attempts count against the same limit as Wait replies
    this->wait_retries_++;
    this->wait_received_ms_ = millis();
  } else {
    ESP_LOGW(TAG, "Giving up repeating the request");
    this->retry_request_pending_ = false;
    this->repeat_failed_();
  }
}

void PowerDelivery::repeat_failed_() {
#ifdef USE_FUSB302B_PPS
  if (this->keepalive_active_) {
    this->keepalive_failed_();
    return;
  }
#endif
  this->request_failed_();
}

#ifdef USE_FUSB302B_PPS
uint32_t PowerDelivery::pps_keepalive_due_in_() const {
  // No keepalive without an object that still names the contract in the newest capabilities
  if (this->state_ != PdState::PD_STATE_EXPLICIT_CONTRACT || this->accepted_contract_.type != PD_PDO_TYPE_AUGMENTED ||
      (this->contract_rdo_ >> 28) == 0)
    return UINT32_MAX;
  const uint32_t elapsed = millis() - this->request_sent_ms_;
  return elapsed >= PPS_KEEPALIVE_MS ? 0 : PPS_KEEPALIVE_MS - elapsed;
}

bool PowerDelivery::pps_keepalive_due_within_(uint32_t ms) const {
  const uint32_t due_in = this->pps_keepalive_due_in_();
  return due_in != UINT32_MAX && due_in <= ms;
}

void PowerDelivery::check_pps_keepalive_(uint32_t lead_ms) {
#ifdef USE_FUSB302B_SOURCE_INFO
  if (this->source_info_query_active_() && this->pps_keepalive_due_within_(lead_ms))
    this->skip_source_info_queries_();
#endif
  if (this->retry_request_pending_ || this->check_ams_() || !this->pps_keepalive_due_within_(lead_ms))
    return;
  if (!this->can_start_ams_()) {
    // Reported, but nothing was sent, so the keepalive stays due and goes out as soon as the source allows it
    if (millis() - this->request_sent_ms_ > PPS_KEEPALIVE_MS + AMS_TIMEOUT_MS)
      this->report_keepalive_failure_();
    return;
  }
  ESP_LOGV(TAG, "Repeating the PPS request");
  // The same contract again, so Accept and PS_RDY change nothing that is published
  this->requested_contract_ = this->accepted_contract_;
  this->last_rdo_ = this->contract_rdo_;
  this->wait_retries_ = 0;
  this->keepalive_active_ = true;
  if (!this->send_request_())
    this->keepalive_failed_();
}

void PowerDelivery::keepalive_failed_() {
  ESP_LOGW(TAG, "PPS request not completed, repeating it");
  // Due again in PPS_KEEPALIVE_RETRY_MS, well before the source drops the contract
  this->request_sent_ms_ = millis() - (PPS_KEEPALIVE_MS - PPS_KEEPALIVE_RETRY_MS);
  this->report_keepalive_failure_();
}

void PowerDelivery::report_keepalive_failure_() {
  // Once until the next PS_RDY, so a source that stays silent does not fire the trigger every second
  if (!this->keepalive_failure_reported_) {
    this->keepalive_failure_reported_ = true;
    this->on_request_failed();
  }
}
#endif

bool PowerDelivery::send_request_() {
  this->set_ams_(true);
  if (this->send_message(this->make_data_msg_(PD_DATA_REQUEST, &this->last_rdo_, 1))) {
#ifdef USE_FUSB302B_PPS
    // Another request keeps the deadline of the contract in place until the source accepts it
    if (this->keepalive_active_)
      this->request_sent_ms_ = millis();
#endif
    return true;
  }
  ESP_LOGW(TAG, "Sending the request failed");
  this->set_ams_(false);
  return false;
}

void PowerDelivery::request_failed_() {
#ifdef USE_FUSB302B_PPS
  if (this->fallback_rdo_ != 0 && this->last_rdo_ != this->fallback_rdo_) {
    this->on_request_failed();
    // USB PD 8.3.3.2.8: a contract that is not in the newest capabilities is invalid and the source returns to default
    // power. vSafe5V is requested instead, through the repeat after Wait, so it waits for SinkTxOk and send failures.
    ESP_LOGW(TAG, "Requesting 5 V instead");
    this->last_rdo_ = this->fallback_rdo_;
    this->requested_contract_ =
        PdContract{PD_PDO_TYPE_FIXED_SUPPLY, 100, static_cast<uint16_t>(this->last_rdo_ & 0x3FF)};
    this->wait_retries_ = 0;
    this->retry_request_pending_ = true;
    this->wait_received_ms_ = millis();
    return;
  }
  this->fallback_rdo_ = 0;
  // The 5 V request for a PPS contract the source no longer offers ended without a contract, so the source is back at
  // default power
  if (this->state_ == PdState::PD_STATE_EXPLICIT_CONTRACT && this->accepted_contract_.type == PD_PDO_TYPE_AUGMENTED &&
      (this->contract_rdo_ >> 28) == 0)
    this->set_state_and_contract_(PdState::PD_STATE_PD_TIMEOUT, DEFAULT_CONTRACT);
#endif
  // A contract already in place stays valid. Without one, report that negotiation is over at default power.
  if (this->state_ == PdState::PD_STATE_DEFAULT_CONTRACT)
    this->set_state_(PdState::PD_STATE_PD_TIMEOUT);
#ifdef USE_FUSB302B_SOURCE_INFO
  // Complete a capabilities change even when the previous explicit contract stays in place.
  this->update_source_info_state_(this->state_);
#endif
  this->on_request_failed();
}

void PowerDelivery::check_transition_timeout_() {
  // The AMS that sent the request only ends on PS_RDY, so an ended AMS while in transition means a timeout
  if (this->state_ != PdState::PD_STATE_TRANSITION || this->check_ams_())
    return;
  ESP_LOGW(TAG, "Source did not report the new supply ready, falling back to default power");
  this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT);
  this->on_transition_timeout();
}

void PowerDelivery::handle_transmit_failed_() {
  // USB PD 6.12.2.2: the counter also moves on after a failed transmission. The source may have received the
  // message and only its GoodCRC was lost, so reusing the MessageID would make it drop the next one as a repeat.
  ESP_LOGD(TAG, "Message %u not acknowledged", this->msg_counter_ % 8);
  this->msg_counter_++;
#ifdef USE_FUSB302B_SOURCE_INFO
  if (this->source_info_query_active_()) {
    ESP_LOGD(TAG, "Source information query was not acknowledged");
    this->finish_source_info_query_();
    return;
  }
#endif
#ifdef USE_FUSB302B_PPS
  // No answer can follow, so repeat the keepalive without waiting for the sequence to time out
  if (this->active_ams_ && this->keepalive_active_) {
    this->set_ams_(false);
    this->keepalive_failed_();
  }
#endif
}

void PowerDelivery::handle_message_(const PdMsg &msg) {
  if (!msg.extended && msg.num_of_obj == 0 && msg.type == PD_CNTRL_GOODCRC) {
    // A GoodCRC carries the MessageID it acknowledges; a duplicate or stray one must not advance the counter
    if (msg.id != this->msg_counter_ % 8) {
      ESP_LOGD(TAG, "Ignoring GoodCRC for MessageID %u, expected %u", msg.id, this->msg_counter_ % 8);
      return;
    }
    // Our last message was received, so the next one gets a new MessageID
    this->msg_counter_++;
    return;
  }
  // USB PD 6.2.1.1.5: until source capabilities set the revision, answer with the lower of the sender's and ours
  if (!this->revision_from_source_)
    this->spec_revision_ = std::min(msg.spec_rev, PD_SPEC_REV_3);
  // Soft_Reset always has MessageID 0, so it must not be dropped as a retransmission of the last message
  if (!msg.extended && msg.num_of_obj == 0 && msg.type == PD_CNTRL_SOFT_RESET) {
    this->handle_soft_reset_(msg);
    return;
  }
  // Retransmissions repeat the MessageID of a message that was already handled
  if (msg.id == this->last_received_msg_id_)
    return;
  this->last_received_msg_id_ = msg.id;

  if (!msg.extended && msg.num_of_obj == 0) {
    this->handle_control_message_(msg);
  } else {
    this->handle_data_message_(msg);
  }
}

void PowerDelivery::handle_data_message_(const PdMsg &msg) {
#ifdef USE_FUSB302B_SOURCE_INFO
  if (this->handle_source_info_message_(msg))
    return;
#endif
  // Alert needs no answer beyond GoodCRC. This driver supports no BIST mode and ignores BIST requests.
  if (!msg.extended && (msg.type == PD_DATA_ALERT || msg.type == PD_DATA_BIST)) {
    ESP_LOGD(TAG, "%s received", msg.type == PD_DATA_ALERT ? LOG_STR_LITERAL("Alert") : LOG_STR_LITERAL("BIST"));
    return;
  }
  if (msg.extended || msg.type != PD_DATA_SOURCE_CAP) {
    ESP_LOGV(TAG, "Unsupported data message type %u%s", msg.type,
             msg.extended ? LOG_STR_LITERAL(" (extended)") : LOG_STR_LITERAL(""));
    // In PD 2.0, Vendor_Defined messages must not be answered with Reject, so unsupported data messages are
    // ignored. PD 3.0 answers every other unsupported message with Not_Supported.
    if (this->spec_revision_ == PD_SPEC_REV_3)
      this->send_message(this->make_control_msg_(PD_CNTRL_NOT_SUPPORTED));
    return;
  }
  // Both sides use the lower of their two revisions
  this->spec_revision_ = std::min(msg.spec_rev, PD_SPEC_REV_3);
  this->revision_from_source_ = true;
#ifdef USE_FUSB302B_SOURCE_INFO
  if (this->source_info_query_active_())
    this->skip_source_info_queries_();
  this->store_source_capabilities_(msg);
#endif
  this->on_source_caps_received();
  this->respond_to_source_caps_(msg);
}

void PowerDelivery::handle_control_message_(const PdMsg &msg) {
#ifdef USE_FUSB302B_SOURCE_INFO
  if (this->source_info_query_active_() && this->check_ams_()) {
    if (msg.type == PD_CNTRL_REJECT || msg.type == PD_CNTRL_NOT_SUPPORTED || msg.type == PD_CNTRL_WAIT) {
      ESP_LOGD(TAG, "Source declined the information query");
      this->finish_source_info_query_();
      return;
    }
    if (msg.type == PD_CNTRL_ACCEPT || msg.type == PD_CNTRL_PS_RDY)
      return;
  }
#endif
  switch (msg.type) {
    case PD_CNTRL_ACCEPT:
      if (!this->check_ams_()) {
        ESP_LOGD(TAG, "Ignoring Accept outside a request");
        break;
      }
      this->ps_rdy_expected_ = true;
#ifdef USE_FUSB302B_PPS
      this->fallback_rdo_ = 0;
      this->request_sent_ms_ = millis();
#endif
      if (this->requested_contract_ != this->accepted_contract_)
        this->set_state_and_contract_(PdState::PD_STATE_TRANSITION, this->requested_contract_);
      break;
    case PD_CNTRL_PS_RDY:
      // check_ams_() first, so a PS_RDY that arrives after the sequence timed out is ignored too
      if (!this->check_ams_() || !this->ps_rdy_expected_) {
        ESP_LOGD(TAG, "Ignoring PS_RDY without an accepted request");
        break;
      }
      this->set_ams_(false);
#ifdef USE_FUSB302B_PPS
      this->contract_rdo_ = this->last_rdo_;
      this->keepalive_failure_reported_ = false;
#endif
      this->set_state_(PdState::PD_STATE_EXPLICIT_CONTRACT);
      break;
    case PD_CNTRL_REJECT:
      if (!this->check_ams_()) {
        ESP_LOGD(TAG, "Ignoring Reject outside a request");
        break;
      }
      ESP_LOGW(TAG, "Source rejected the request");
      this->set_ams_(false);
      this->request_failed_();
      break;
    case PD_CNTRL_WAIT:
      if (!this->check_ams_()) {
        ESP_LOGD(TAG, "Ignoring Wait outside a request");
        break;
      }
      this->set_ams_(false);
      if (this->wait_retries_ < MAX_WAIT_RETRIES) {
        ESP_LOGD(TAG, "Source asked to wait, repeating the request");
        this->wait_retries_++;
        this->retry_request_pending_ = true;
        this->wait_received_ms_ = millis();
      } else {
        ESP_LOGW(TAG, "Source kept answering Wait, giving up");
        this->repeat_failed_();
      }
      break;
    case PD_CNTRL_PING:
    case PD_CNTRL_NOT_SUPPORTED:
      break;
    case PD_CNTRL_GET_SINK_CAP: {
      // 5 V first, then the requested voltage. Higher Capability tells the source that 5 V is not enough for
      // full operation.
      const uint16_t request = this->request_voltage_;  // 100 mV units
      const uint16_t request_v = request * 2;           // 50 mV units
      uint32_t pdos[2];
      uint8_t count = 0;
      pdos[count++] = sink_fixed_pdo(100, SINK_PDO_CURRENT) | SINK_PDO_USB_COMMS_CAPABLE |
                      (request_v > 100 ? SINK_PDO_HIGHER_CAPABILITY : 0);
      if (request_v > 100)
        pdos[count++] = sink_fixed_pdo(request_v, SINK_PDO_CURRENT);
#ifdef USE_FUSB302B_PPS
      // A voltage no fixed supply offers can only come from PPS, which needs PD 3.0. Such a voltage is above 5 V, so
      // it replaces the second object.
      if (this->pps_ && this->spec_revision_ == PD_SPEC_REV_3 && !is_fixed_supply_voltage(request))
        pdos[1] = sink_pps_apdo(request, request, SINK_PDO_CURRENT / 5);
#endif
      this->send_message(this->make_data_msg_(PD_DATA_SINK_CAP, pdos, count));
      break;
    }
    default:
      // PD 2.0 has no Not_Supported message
      this->send_message(
          this->make_control_msg_(this->spec_revision_ == PD_SPEC_REV_3 ? PD_CNTRL_NOT_SUPPORTED : PD_CNTRL_REJECT));
      break;
  }
}

void PowerDelivery::handle_soft_reset_(const PdMsg &msg) {
  this->reset_protocol_(false);
  this->last_received_msg_id_ = msg.id;
  // If this fails the source escalates to a hard reset. The hook still runs, so the PHY starts waiting for source
  // capabilities and recovers on its own if neither follows.
  if (!this->send_message(this->make_control_msg_(PD_CNTRL_ACCEPT))) {
    ESP_LOGW(TAG, "Accepting the soft reset failed");
  }
  // A soft reset keeps the power level, but the outcome of a transition in progress is unknown
  if (this->state_ == PdState::PD_STATE_TRANSITION)
    this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT);
  this->on_soft_reset_received();
}

void PowerDelivery::respond_to_source_caps_(const PdMsg &msg) {
  // A fixed supply at exactly the requested voltage, else (with PPS) a PPS range that covers it, else the highest fixed
  // supply below it. The first PDO is always the 5 V fixed supply.
  const uint16_t request = this->request_voltage_;  // 100 mV units
  const uint16_t request_v = request * 2;           // 50 mV units
  PdContract selected{};
  uint8_t position = 0;  // 1-based object position, 0 = none
#ifdef USE_FUSB302B_PPS
  uint8_t pps_position = 0;  // first PPS object that covers the request
  uint8_t pps_current = 0;   // 50 mA units
  // Object positions refer to the newest capabilities. If the request below ends without a new contract, a PPS contract
  // in place stays, and its keepalive must name an object that still covers its voltage and current.
  const bool pps_contract =
      this->state_ == PdState::PD_STATE_EXPLICIT_CONTRACT && this->accepted_contract_.type == PD_PDO_TYPE_AUGMENTED;
  const uint16_t contract_v = this->accepted_contract_.max_v / 2;  // 100 mV units
  const uint16_t contract_i = this->accepted_contract_.max_i / 5;  // 50 mA units
  const uint8_t contract_position = this->contract_rdo_ >> 28;
  uint8_t keepalive_position = 0;
#endif
  for (uint8_t idx = 0; idx < msg.num_of_obj; idx++) {
    const uint32_t pdo = msg.data_objects[idx];
    PdContract info = parse_pdo(pdo);
#ifdef USE_FUSB302B_PPS
    // The first PPS range that covers the request; current in 50 mA units
    if (pps_position == 0 && pps_apdo_covers(pdo, request)) {
      pps_position = idx + 1;
      pps_current = pdo & 0x7F;
    }
    // The object of the contract keeps its place if it still covers it
    if (pps_contract && pps_apdo_covers(pdo, contract_v) && (pdo & 0x7F) >= contract_i &&
        (keepalive_position == 0 || idx + 1 == contract_position))
      keepalive_position = idx + 1;
#endif
    if (info.type != PD_PDO_TYPE_FIXED_SUPPLY)
      continue;
    if (position == 0 || (info.max_v <= request_v && info.max_v > selected.max_v)) {
      selected = info;
      position = idx + 1;
    }
  }

  uint32_t rdo = RDO_FLAGS;
  if (position == 0) {
    ESP_LOGW(TAG, "No usable PDO in source capabilities, requesting 5 V");
    // Object 1 (5 V fixed supply), 300 mA maximum, 100 mA operating current
    selected = PdContract{PD_PDO_TYPE_FIXED_SUPPLY, 100, 30};
    position = 1;
    rdo |= (30u << 0) | (10u << 10);
  } else {
    // Request the full current the source offers
    const uint32_t current = selected.max_i;
    rdo |= (current << 0) | (current << 10);
  }
#ifdef USE_FUSB302B_PPS
  // A fixed supply with exactly the requested voltage is preferred; PPS needs PD 3.0
  if (this->pps_ && this->spec_revision_ == PD_SPEC_REV_3 && pps_position != 0 && selected.max_v != request_v) {
    // Programmable Request Data Object: output voltage in 20 mV units, operating current in 50 mA units
    selected = PdContract{PD_PDO_TYPE_AUGMENTED, request_v, static_cast<uint16_t>(pps_current * 5)};
    position = pps_position;
    rdo = RDO_FLAGS | (static_cast<uint32_t>(request * 5) << 9) | pps_current;
  } else if (this->pps_ && selected.max_v != request_v) {
    ESP_LOGW(TAG, "No PPS supply for %.1f V: %s", request * 0.1f,
             this->spec_revision_ != PD_SPEC_REV_3 ? LOG_STR_LITERAL("source uses PD 2.0")
                                                   : LOG_STR_LITERAL("no PPS range covers it"));
  }
#endif
  rdo |= static_cast<uint32_t>(position) << 28;
#ifdef USE_FUSB302B_PPS
  ESP_LOGD(TAG, "Requesting PDO %u: %.2f V%s", position, selected.max_v * 0.05f,
           selected.type == PD_PDO_TYPE_AUGMENTED ? LOG_STR_LITERAL(" (PPS)") : LOG_STR_LITERAL(""));
  this->fallback_rdo_ = 0;
  if (keepalive_position != 0) {
    this->contract_rdo_ = (this->contract_rdo_ & 0x0FFFFFFF) | (static_cast<uint32_t>(keepalive_position) << 28);
  } else if (pps_contract) {
    // The source no longer offers the contract. Its old position may now name another supply, so position 0 (none)
    // stops the keepalive. Unless this request is already for vSafe5V, 5 V follows if it ends without a contract.
    ESP_LOGW(TAG, "Source no longer offers the PPS contract");
    this->contract_rdo_ &= 0x0FFFFFFF;
    if (position != 1 || selected.type != PD_PDO_TYPE_FIXED_SUPPLY) {
      // Object 1 is always the 5 V fixed supply; its full current, like any fixed request
      const uint32_t current = parse_pdo(msg.data_objects[0]).max_i;
      this->fallback_rdo_ = RDO_FLAGS | (1u << 28) | (current << 10) | current;
    }
  }
  this->keepalive_active_ = false;
#else
  ESP_LOGD(TAG, "Requesting PDO %u: %.2f V", position, selected.max_v * 0.05f);
#endif
  this->requested_contract_ = selected;
  this->last_rdo_ = rdo;
  this->retry_request_pending_ = false;
  this->wait_retries_ = 0;
  // A repeat would come too late: the source resets if it gets no Request within tSenderResponse (24-30 ms)
  if (!this->send_request_())
    this->request_failed_();
}

}  // namespace esphome::fusb302b
