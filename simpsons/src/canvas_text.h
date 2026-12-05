#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace canvas {

// Converts UTF-8 text into the game font's single-byte Latin-1 glyph table.
//
// Rejects overlong encodings, UTF-16 surrogates, and out-of-range code points.
// Transliterates common Unicode punctuation and Latin Extended-A characters
// used in UI strings, achievements, and file paths into readable ASCII/Latin-1
// equivalents rather than emitting '?'; truly unrepresentable scripts fall back
// to '?'.
inline std::string Utf8ToLatin1(std::string_view text) {
  std::string out;
  out.reserve(text.size());

  auto emit_codepoint = [&out](uint32_t cp) {
    // Non-breaking space -> ordinary space so fonts without glyph 0xA0 render cleanly.
    if (cp == 0x00A0u) {
      out += ' ';
      return;
    }
    // Printable ASCII and Latin-1 Supplement (excluding C1 controls 0x80..0x9F).
    if (cp < 0x80u || (cp >= 0xA1u && cp <= 0xFFu)) {
      out += static_cast<char>(cp);
      return;
    }
    if (cp >= 0x80u && cp <= 0x9Fu) {
      out += '?';
      return;
    }

    switch (cp) {
      // Common Unicode typography & symbols
      case 0x2013u:  // EN DASH
      case 0x2014u:  // EM DASH
      case 0x2212u:  // MINUS SIGN
        out += '-';
        return;
      case 0x2018u:  // LEFT SINGLE QUOTATION MARK
      case 0x2019u:  // RIGHT SINGLE QUOTATION MARK
      case 0x2032u:  // PRIME
        out += '\'';
        return;
      case 0x201Cu:  // LEFT DOUBLE QUOTATION MARK
      case 0x201Du:  // RIGHT DOUBLE QUOTATION MARK
      case 0x2033u:  // DOUBLE PRIME
        out += '"';
        return;
      case 0x2022u:  // BULLET
        out += '*';
        return;
      case 0x2026u:  // HORIZONTAL ELLIPSIS
        out += "...";
        return;
      case 0x2190u:  // LEFTWARDS ARROW
        out += "<-";
        return;
      case 0x2192u:  // RIGHTWARDS ARROW
        out += "->";
        return;
      case 0x2122u:  // TRADE MARK SIGN
        out += "TM";
        return;
      case 0x20ACu:  // EURO SIGN
        out += "EUR";
        return;

      // Latin Extended-A transliterations
      case 0x0100u: case 0x0102u: case 0x0104u: out += 'A'; return;
      case 0x0101u: case 0x0103u: case 0x0105u: out += 'a'; return;
      case 0x0106u: case 0x0108u: case 0x010Au: case 0x010Cu: out += 'C'; return;
      case 0x0107u: case 0x0109u: case 0x010Bu: case 0x010Du: out += 'c'; return;
      case 0x010Eu: case 0x0110u: out += 'D'; return;
      case 0x010Fu: case 0x0111u: out += 'd'; return;
      case 0x0112u: case 0x0114u: case 0x0116u: case 0x0118u: case 0x011Au: out += 'E'; return;
      case 0x0113u: case 0x0115u: case 0x0117u: case 0x0119u: case 0x011Bu: out += 'e'; return;
      case 0x011Cu: case 0x011Eu: case 0x0120u: case 0x0122u: out += 'G'; return;
      case 0x011Du: case 0x011Fu: case 0x0121u: case 0x0123u: out += 'g'; return;
      case 0x0124u: case 0x0126u: out += 'H'; return;
      case 0x0125u: case 0x0127u: out += 'h'; return;
      case 0x0128u: case 0x012Au: case 0x012Cu: case 0x012Eu: case 0x0130u: out += 'I'; return;
      case 0x0129u: case 0x012Bu: case 0x012Du: case 0x012Fu: case 0x0131u: out += 'i'; return;
      case 0x0134u: out += 'J'; return;
      case 0x0135u: out += 'j'; return;
      case 0x0136u: out += 'K'; return;
      case 0x0137u: out += 'k'; return;
      case 0x0139u: case 0x013Bu: case 0x013Du: case 0x013Fu: case 0x0141u: out += 'L'; return;
      case 0x013Au: case 0x013Cu: case 0x013Eu: case 0x0140u: case 0x0142u: out += 'l'; return;
      case 0x0143u: case 0x0145u: case 0x0147u: out += 'N'; return;
      case 0x0144u: case 0x0146u: case 0x0148u: out += 'n'; return;
      case 0x014Cu: case 0x014Eu: case 0x0150u: out += 'O'; return;
      case 0x014Du: case 0x014Fu: case 0x0151u: out += 'o'; return;
      case 0x0152u: out += "OE"; return;
      case 0x0153u: out += "oe"; return;
      case 0x0154u: case 0x0156u: case 0x0158u: out += 'R'; return;
      case 0x0155u: case 0x0157u: case 0x0159u: out += 'r'; return;
      case 0x015Au: case 0x015Cu: case 0x015Eu: case 0x0160u: out += 'S'; return;
      case 0x015Bu: case 0x015Du: case 0x015Fu: case 0x0161u: out += 's'; return;
      case 0x0162u: case 0x0164u: case 0x0166u: out += 'T'; return;
      case 0x0163u: case 0x0165u: case 0x0167u: out += 't'; return;
      case 0x0168u: case 0x016Au: case 0x016Cu: case 0x016Eu: case 0x0170u: case 0x0172u:
        out += 'U';
        return;
      case 0x0169u: case 0x016Bu: case 0x016Du: case 0x016Fu: case 0x0171u: case 0x0173u:
        out += 'u';
        return;
      case 0x0174u: out += 'W'; return;
      case 0x0175u: out += 'w'; return;
      case 0x0176u: case 0x0178u: out += 'Y'; return;
      case 0x0177u: out += 'y'; return;
      case 0x0179u: case 0x017Bu: case 0x017Du: out += 'Z'; return;
      case 0x017Au: case 0x017Cu: case 0x017Eu: out += 'z'; return;

      default:
        out += '?';
        return;
    }
  };

  for (size_t i = 0; i < text.size(); ++i) {
    const uint8_t b = static_cast<uint8_t>(text[i]);
    if (b < 0x80u) {
      out += static_cast<char>(b);
      continue;
    }
    size_t extra = 0;
    uint32_t min_cp = 0;
    uint32_t code = 0;
    if ((b & 0xE0u) == 0xC0u) {
      extra = 1;
      min_cp = 0x80u;
      code = b & 0x1Fu;
    } else if ((b & 0xF0u) == 0xE0u) {
      extra = 2;
      min_cp = 0x800u;
      code = b & 0x0Fu;
    } else if ((b & 0xF8u) == 0xF0u) {
      extra = 3;
      min_cp = 0x10000u;
      code = b & 0x07u;
    } else {
      // Stray continuation byte or invalid lead byte (>= 0xF8).
      continue;
    }

    size_t j = 1;
    for (; j <= extra && i + j < text.size() &&
           (static_cast<uint8_t>(text[i + j]) & 0xC0u) == 0x80u;
         ++j) {
      code = (code << 6) | (static_cast<uint8_t>(text[i + j]) & 0x3Fu);
    }
    i += j - 1;
    if (j <= extra) {
      // Truncated multi-byte sequence.
      continue;
    }
    // Reject overlong encodings, UTF-16 surrogates, and > U+10FFFF.
    if (code < min_cp || (code >= 0xD800u && code <= 0xDFFFu) || code > 0x10FFFFu) {
      continue;
    }
    emit_codepoint(code);
  }
  return out;
}

}  // namespace canvas
