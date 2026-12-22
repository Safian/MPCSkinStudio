// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lossless JSON model of a skin file, a port of scripts/skin-format.py (`loads`/`dumps` with
// preserve_numbers) and tools/reference/skin_json.py. Objects are ordered key/value pairs (duplicate keys and
// order survive), numbers keep their source text and strings keep their source token when it is not the
// canonical encoding. The output formatting is fixed: one JSON element per line, one space of indent per level.
import 'dart:convert';

/// A refused operation or a document that cannot be read; the message is the user-visible reason.
class CoreError implements Exception {
  const CoreError(this.message);
  final String message;
  @override
  String toString() => message;
}

/// A string whose source token (quotes and escapes as read) is not what the canonical encoder writes.
class RawString {
  const RawString(this.value, this.raw);
  final String value;
  final String raw;
  @override
  String toString() => value;
}

/// A number with the exact text it was read from.
class RawNumber {
  const RawNumber(this.value, this.raw);

  /// For newly authored floats. A JS number alone loses the distinction
  /// between 31 and 31.0 before the JSON writer can inspect it.
  factory RawNumber.floating(double value) => RawNumber(value, pythonFloatText(value));

  final num value;
  final String raw;
  @override
  String toString() => raw;
}

/// One member of an object. `keyRaw` is the source token of the key when it is not canonical.
class Pair {
  Pair(this.key, this.value, [this.keyRaw]);
  final String key;
  final String? keyRaw;
  Object? value;
}

/// A JSON object as an ordered list of pairs.
class Obj {
  Obj([Iterable<Pair>? pairs]) : pairs = [...?pairs];
  final List<Pair> pairs;
  int get length => pairs.length;
  bool get isEmpty => pairs.isEmpty;
}

Object? unraw(Object? value) => value is RawString
    ? value.value
    : value is RawNumber
    ? value.value
    : value;

/// The first value of [key]; raises when [obj] is not an object or the key is missing.
Object? get(Object? obj, String key) {
  if (obj is! Obj) throw CoreError('Expected object for $key');
  for (final pair in obj.pairs) {
    if (pair.key == key) return unraw(pair.value);
  }
  throw CoreError('Missing key $key');
}

bool has(Object? obj, String key) => obj is Obj && obj.pairs.any((pair) => pair.key == key);

Object? pop(Obj obj, String key) {
  final value = get(obj, key);
  obj.pairs.removeWhere((pair) => pair.key == key);
  return value;
}

void put(Obj obj, String key, Object? value, {String? before}) {
  if (has(obj, key)) throw CoreError('Duplicate key $key');
  var index = obj.pairs.indexWhere((pair) => pair.key == before);
  if (index < 0) index = obj.pairs.length;
  obj.pairs.insert(index, Pair(key, value));
}

/// Set the one member [key]; raises when it is missing or ambiguous.
void replace(Obj obj, String key, Object? value) {
  final positions = [
    for (var i = 0; i < obj.pairs.length; i++)
      if (obj.pairs[i].key == key) i,
  ];
  if (positions.length != 1) throw CoreError('Missing or ambiguous editable field: $key');
  obj.pairs[positions.single].value = value;
}

/// Projection only: objects become maps (first duplicate wins), raw tokens become plain strings and numbers.
Object? plain(Object? value) {
  if (value is Obj) {
    final result = <String, dynamic>{};
    for (final pair in value.pairs) {
      result.putIfAbsent(pair.key, () => plain(pair.value));
    }
    return result;
  }
  if (value is List) return [for (final item in value) plain(item)];
  return unraw(value);
}

Object? fromPlain(Object? value) {
  if (value is Obj) return value;
  if (value is Map) {
    return Obj([for (final e in value.entries) Pair(e.key as String, fromPlain(e.value))]);
  }
  if (value is List) return [for (final item in value) fromPlain(item)];
  return value;
}

/// A deep copy that keeps every raw token.
Object? deepCopy(Object? value) {
  if (value is Obj) {
    return Obj([for (final pair in value.pairs) Pair(pair.key, deepCopy(pair.value), pair.keyRaw)]);
  }
  if (value is List) return [for (final item in value) deepCopy(item)];
  return value;
}

// ---------------------------------------------------------------------------------------------------------------
// string encoding

/// `json.dumps(text, ensure_ascii=False)`.
String encodeString(String text) {
  final out = StringBuffer('"');
  for (final unit in text.codeUnits) {
    switch (unit) {
      case 0x22:
        out.write('\\"');
      case 0x5c:
        out.write('\\\\');
      case 0x0a:
        out.write('\\n');
      case 0x0d:
        out.write('\\r');
      case 0x09:
        out.write('\\t');
      case 0x08:
        out.write('\\b');
      case 0x0c:
        out.write('\\f');
      default:
        if (unit < 0x20) {
          out.write('\\u${unit.toRadixString(16).padLeft(4, '0')}');
        } else {
          out.writeCharCode(unit);
        }
    }
  }
  out.write('"');
  return out.toString();
}

// ---------------------------------------------------------------------------------------------------------------
// parser

class _Parser {
  _Parser(this.text);
  final String text;
  int pos = 0;

  Never fail(String message) => throw CoreError('$message: char $pos');

  void whitespace() {
    while (pos < text.length) {
      final c = text.codeUnitAt(pos);
      if (c == 0x20 || c == 0x09 || c == 0x0a || c == 0x0d) {
        pos++;
      } else {
        break;
      }
    }
  }

  Object? document() {
    whitespace();
    final value = this.value();
    whitespace();
    if (pos != text.length) fail('Extra data');
    return value;
  }

  Object? value() {
    if (pos >= text.length) fail('Expecting value');
    final c = text[pos];
    switch (c) {
      case '{':
        return object();
      case '[':
        return array();
      case '"':
        return stringValue();
      case 't':
        return literal('true', true);
      case 'f':
        return literal('false', false);
      case 'n':
        return literal('null', null);
      default:
        if (c == '-' || (c.codeUnitAt(0) >= 0x30 && c.codeUnitAt(0) <= 0x39)) return number();
        if (text.startsWith('NaN', pos) ||
            text.startsWith('Infinity', pos) ||
            text.startsWith('-Infinity', pos)) {
          throw CoreError(
            'Invalid JSON constant: ${text.substring(pos).split(RegExp(r'[^A-Za-z\-]')).first}',
          );
        }
        fail('Expecting value');
    }
  }

  Object? literal(String word, Object? result) {
    if (!text.startsWith(word, pos)) fail('Expecting value');
    pos += word.length;
    return result;
  }

  static final _number = RegExp(r'-?(?:0|[1-9][0-9]*)(\.[0-9]+)?([eE][-+]?[0-9]+)?');

  Object number() {
    final match = _number.matchAsPrefix(text, pos);
    if (match == null) fail('Expecting value');
    final token = match.group(0)!;
    pos += token.length;
    final isFloat = match.group(1) != null || match.group(2) != null;
    final num value;
    if (isFloat) {
      value = double.parse(token);
    } else {
      value = int.tryParse(token) ?? double.parse(token);
    }
    return RawNumber(value, token);
  }

  /// Returns the decoded value and, only for noncanonical strings, the raw token.
  (String, String?) stringToken() {
    final start = pos;
    pos++; // opening quote
    // Most keys and values have no escapes. Their source token is already
    // canonical, so avoid a second substring and re-encoding each one.
    while (pos < text.length) {
      final unit = text.codeUnitAt(pos);
      if (unit == 0x22) return (text.substring(start + 1, pos++), null);
      if (unit == 0x5c) break;
      if (unit < 0x20) fail('Invalid control character at');
      pos++;
    }
    final out = StringBuffer(text.substring(start + 1, pos));
    while (true) {
      if (pos >= text.length) fail('Unterminated string starting at');
      final c = text.codeUnitAt(pos);
      if (c == 0x22) {
        pos++;
        break;
      }
      if (c == 0x5c) {
        pos++;
        if (pos >= text.length) fail('Unterminated string starting at');
        final e = text[pos];
        switch (e) {
          case '"':
            out.write('"');
          case '\\':
            out.write('\\');
          case '/':
            out.write('/');
          case 'b':
            out.write('\b');
          case 'f':
            out.write('\f');
          case 'n':
            out.write('\n');
          case 'r':
            out.write('\r');
          case 't':
            out.write('\t');
          case 'u':
            if (pos + 4 >= text.length) fail('Invalid \\uXXXX escape');
            final hex = text.substring(pos + 1, pos + 5);
            final code = int.tryParse(hex, radix: 16);
            if (code == null || hex.contains(RegExp(r'[^0-9a-fA-F]'))) {
              fail('Invalid \\uXXXX escape');
            }
            out.writeCharCode(code);
            pos += 4;
          default:
            fail('Invalid \\escape');
        }
        pos++;
        continue;
      }
      if (c < 0x20) fail('Invalid control character at');
      out.writeCharCode(c);
      pos++;
    }
    final value = out.toString(), raw = text.substring(start, pos);
    return (value, encodeString(value) == raw ? null : raw);
  }

  Object stringValue() {
    final (value, raw) = stringToken();
    return raw == null ? value : RawString(value, raw);
  }

  Obj object() {
    pos++;
    final obj = Obj();
    whitespace();
    if (pos < text.length && text[pos] == '}') {
      pos++;
      return obj;
    }
    while (true) {
      whitespace();
      if (pos >= text.length || text[pos] != '"') {
        fail('Expecting property name enclosed in double quotes');
      }
      final (key, raw) = stringToken();
      whitespace();
      if (pos >= text.length || text[pos] != ':') fail("Expecting ':' delimiter");
      pos++;
      whitespace();
      final value = this.value();
      obj.pairs.add(Pair(key, value, raw));
      whitespace();
      if (pos < text.length && text[pos] == ',') {
        pos++;
        continue;
      }
      if (pos < text.length && text[pos] == '}') {
        pos++;
        return obj;
      }
      fail("Expecting ',' delimiter");
    }
  }

  List<Object?> array() {
    pos++;
    final list = <Object?>[];
    whitespace();
    if (pos < text.length && text[pos] == ']') {
      pos++;
      return list;
    }
    while (true) {
      whitespace();
      list.add(value());
      whitespace();
      if (pos < text.length && text[pos] == ',') {
        pos++;
        continue;
      }
      if (pos < text.length && text[pos] == ']') {
        pos++;
        return list;
      }
      fail("Expecting ',' delimiter");
    }
  }
}

/// `skin-format.py loads(text, preserve_numbers=True)`.
Object? parseLossless(String text) => _Parser(text).document();

// ---------------------------------------------------------------------------------------------------------------
// duplicate-key policy (validate_synthyboy_skin.dedupe)

String pyRepr(String text) {
  final quote = text.contains("'") && !text.contains('"') ? '"' : "'";
  final out = StringBuffer(quote);
  for (final unit in text.runes) {
    final ch = String.fromCharCode(unit);
    if (ch == '\\') {
      out.write('\\\\');
    } else if (ch == quote) {
      out.write('\\$quote');
    } else if (ch == '\n') {
      out.write('\\n');
    } else if (ch == '\r') {
      out.write('\\r');
    } else if (ch == '\t') {
      out.write('\\t');
    } else if (unit < 0x20 || unit == 0x7f) {
      out.write('\\x${unit.toRadixString(16).padLeft(2, '0')}');
    } else {
      out.write(ch);
    }
  }
  out.write(quote);
  return out.toString();
}

/// `str((path, message))` of a Python tuple, the text the validator's first error carries.
String errorTuple(String path, String message) => '(${pyRepr(path)}, ${pyRepr(message)})';

String jsonPath(List<Object> parts) {
  final out = StringBuffer(r'$');
  for (final part in parts) {
    if (part is int) {
      out.write('[$part]');
    } else if (RegExp(r'^\w+$').hasMatch(part as String)) {
      out.write('.$part');
    } else {
      out.write('["$part"]');
    }
  }
  return out.toString();
}

/// Collects the duplicate-key findings of [node]; only the `version` key of a component's `data` may repeat.
void duplicateKeys(Object? node, List<Object> path, List<(String, String)> errors) {
  _checkKeys(node, List<Object>.of(path), errors);
}

// Reuse one path stack for the entire tree. Only an error needs a rendered path.
void _checkKeys(Object? node, List<Object> path, List<(String, String)> errors) {
  if (node is Obj) {
    final seen = <String>{};
    for (final pair in node.pairs) {
      path.add(pair.key);
      _checkKeys(pair.value, path, errors);
      if (!seen.add(pair.key)) {
        final tolerated =
            pair.key == 'version' &&
            path.length >= 3 &&
            path[path.length - 3] == 'componentData' &&
            path[path.length - 2] == 'data';
        if (!tolerated) {
          errors.add((
            jsonPath(path),
            "duplicate key '${pair.key}' (only the 'version' key of a component's data is a proven duplicate)",
          ));
        }
      }
      path.removeLast();
    }
  } else if (node is List) {
    for (var i = 0; i < node.length; i++) {
      path.add(i);
      _checkKeys(node[i], path, errors);
      path.removeLast();
    }
  }
}

/// `skin_json.loads`: the lossless document, refused when it repeats a key the validator does not tolerate.
Object? loads(String text) {
  final value = parseLossless(text);
  final errors = <(String, String)>[];
  duplicateKeys(value, [], errors);
  if (errors.isNotEmpty) throw CoreError(errorTuple(errors.first.$1, errors.first.$2));
  return value;
}

/// A plain (maps and lists) view of [text] with the validator's duplicate policy: first key wins, findings collected.
Object? loadsPlain(String text, List<(String, String)> errors) {
  final value = parseLossless(text);
  duplicateKeys(value, [], errors);
  return plain(value);
}

// ---------------------------------------------------------------------------------------------------------------
// writer

/// Python's shortest round-tripping float notation, including whole-valued
/// doubles and its exponent cutoffs. Imported tokens bypass this formatting.
String pythonFloatText(double value) {
  if (!value.isFinite) throw const CoreError('Out of range float values are not JSON compliant');
  if (value == 0) return value.isNegative ? '-0.0' : '0.0';
  if (value.abs() < 1e-4 || value.abs() >= 1e16) {
    final parts = value.toStringAsExponential().split('e');
    final exponent = int.parse(parts.last);
    final digits = exponent.abs().toString().padLeft(2, '0');
    return "${parts.first}e${exponent < 0 ? '-' : '+'}$digits";
  }
  final text = value.toString();
  return text.contains('.') ? text : '$text.0';
}

String _numberText(num value) {
  if (value is int && !(value == 0 && value.isNegative)) return value.toString();
  return pythonFloatText(value.toDouble());
}

void _scalar(Object? value, StringBuffer out) {
  if (value is RawString) {
    out.write(value.raw);
  } else if (value is RawNumber) {
    out.write(value.raw);
  } else if (value is String) {
    out.write(encodeString(value));
  } else if (value is bool) {
    out.write(value ? 'true' : 'false');
  } else if (value == null) {
    out.write('null');
  } else if (value is num) {
    out.write(_numberText(value));
  } else {
    throw CoreError('Cannot write ${value.runtimeType}');
  }
}

void _dump(Object? value, int indent, StringBuffer out) {
  late final pad = ' ' * indent;
  if (value is Map) value = fromPlain(value);
  if (value is Obj) {
    if (value.isEmpty) {
      out.write('{}');
      return;
    }
    out.write('{\n');
    for (var i = 0; i < value.pairs.length; i++) {
      final pair = value.pairs[i];
      out.write('$pad ${pair.keyRaw ?? encodeString(pair.key)}: ');
      _dump(pair.value, indent + 1, out);
      out.write(i < value.pairs.length - 1 ? ',\n' : '\n');
    }
    out.write('$pad}');
  } else if (value is List) {
    if (value.isEmpty) {
      out.write('[]');
      return;
    }
    out.write('[\n');
    for (var i = 0; i < value.length; i++) {
      out.write('$pad ');
      _dump(value[i], indent + 1, out);
      out.write(i < value.length - 1 ? ',\n' : '\n');
    }
    out.write('$pad]');
  } else {
    _scalar(value, out);
  }
}

/// `skin_json.dumps`: the document in the fixed layout, ending in a newline.
String dumps(Object? value) {
  final out = StringBuffer();
  _dump(fromPlain(value), 0, out);
  out.write('\n');
  return out.toString();
}

List<int> dumpsBytes(Object? value) => utf8.encode(dumps(value));
