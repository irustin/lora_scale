// ChirpStack v4 uplink codec for the lora_scale firmware.
//
// Wire format (FPort 2, big-endian, 10 bytes, version 1):
//
//   byte 0     uint8   version            (0x01)
//   byte 1     uint8   flags              (bit0 cal_valid, bit1 have_sample)
//   bytes 2-3  int16   vbatt_dv           (1/10 V; 0x8000 == unknown)
//   bytes 4-5  int16   grams              (clamped to +/-32767)
//   bytes 6-9  int32   raw_adc            (NAU7802 24-bit sample, sign-extended)
//
// Paste this whole file into Device Profile -> Codec on the ChirpStack device
// profile, or load it via the "Codec" YAML import if you manage ChirpStack as
// code.

function decodeUplink(input) {
  var b = input.bytes;
  var fPort = input.fPort;

  if (fPort !== 2) {
    return { errors: ["unexpected fPort " + fPort + " (want 2)"] };
  }
  if (b.length !== 10) {
    return { errors: ["expected 10 bytes, got " + b.length] };
  }

  var version = b[0];
  if (version !== 0x01) {
    return { errors: ["unknown uplink version 0x" + version.toString(16)] };
  }

  var flags = b[1];

  // int16 vbatt_dv. 0x8000 is reserved to mean "unknown" (battery driver
  // hasn't produced a reading yet).
  var vbattRaw = (b[2] << 8) | b[3];
  if (vbattRaw & 0x8000) { vbattRaw |= 0xFFFF0000; }   // sign-extend to 32-bit
  var vbattV = (vbattRaw === -32768) ? null : vbattRaw / 10.0;

  // int16 grams.
  var grams = (b[4] << 8) | b[5];
  if (grams & 0x8000) { grams |= 0xFFFF0000; }         // sign-extend

  // int32 raw ADC. JS `|` returns a 32-bit signed result, so the assembled
  // value is already correctly signed without extra work.
  var rawAdc = ((b[6] << 24) | (b[7] << 16) | (b[8] << 8) | b[9]) | 0;

  return {
    data: {
      version: version,
      cal_valid:   (flags & 0x01) !== 0,
      have_sample: (flags & 0x02) !== 0,
      vbatt_v:     vbattV,
      grams:       grams,
      raw_adc:     rawAdc,
    },
  };
}

// Downlinks are not used by this firmware yet, but ChirpStack's codec API
// still expects the symbol to exist if you call encodeDownlink from a
// flow/integration.
function encodeDownlink(input) {
  return {
    bytes: [],
    fPort: 1,
    errors: ["no downlink format defined"],
  };
}
