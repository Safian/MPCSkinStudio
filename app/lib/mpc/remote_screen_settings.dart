// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// The Remote Screen switches and password as the MPC keeps them, read over the SSH
/// connection that the user already saved, so that Studio does not ask for the password.
library;

/// Prints only the three lines that matter, from the first settings file that exists.
const remoteScreenSettingsCommand = r'''
for f in /media/az01-internal/Settings/MPC/MPC.settings /data/Settings/MPC/MPC.settings; do
    [ -r "$f" ] || continue
    grep -E 'name="Enhancements\.(Enabled|RemoteScreen|RemoteScreenPassword)"' "$f" || true
    break
done
''';

/// Switches Remote Screen on in the MPC's settings. The MPC app writes its settings when it
/// closes, so it is stopped for the change and started again; an unsaved project is lost.
const remoteScreenEnableCommand = r'''
set -e
for f in /media/az01-internal/Settings/MPC/MPC.settings /data/Settings/MPC/MPC.settings; do
    [ -w "$f" ] && break
done
grep -q 'name="Enhancements.RemoteScreen"' "$f" || { echo 'No Remote Screen setting.' >&2; exit 1; }
trap 'systemctl start acvs' EXIT
systemctl stop acvs
cp "$f" "$f.bak-tuiskindeck"
sed -i -e 's|\(name="Enhancements\.Enabled" val="\)0"|\11"|' \
    -e 's|\(name="Enhancements\.RemoteScreen" val="\)0"|\11"|' "$f"
''';

/// [known] is false when the MPC has no such setting, for example before MPC OS 3.10.1.
typedef RemoteScreenSettings = ({bool known, bool on, String password});

RemoteScreenSettings parseRemoteScreenSettings(String lines) {
  final values = {
    for (final match in RegExp(r'name="Enhancements\.(\w+)" val="([^"]*)"').allMatches(lines))
      match[1]!: _unescape(match[2]!),
  };
  return (
    known: values.isNotEmpty,
    on: values['Enabled'] == '1' && values['RemoteScreen'] == '1',
    password: values['RemoteScreenPassword'] ?? '',
  );
}

String _unescape(String value) => value.replaceAllMapped(
  RegExp(r'&(#x[0-9a-fA-F]+|#\d+|amp|lt|gt|quot|apos);'),
  (match) => switch (match[1]!) {
    'amp' => '&',
    'lt' => '<',
    'gt' => '>',
    'quot' => '"',
    'apos' => "'",
    final code => String.fromCharCode(
      code.startsWith('#x')
          ? int.parse(code.substring(2), radix: 16)
          : int.parse(code.substring(1)),
    ),
  },
);
