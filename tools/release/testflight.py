#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Give an uploaded build to the external (public link) TestFlight groups and submit it for beta review.

Waits until App Store Connect has processed the build. Safe to run twice. Needs PyJWT with cryptography.
"""
import argparse
import json
import time
import urllib.error
import urllib.parse
import urllib.request

import jwt

API = "https://api.appstoreconnect.apple.com"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("key", "key-id", "issuer", "bundle-id", "version", "build", "whats-new"):
        parser.add_argument(f"--{name}", required=True)
    parser.add_argument("--list", action="store_true", help="show the beta groups, description and review details, change nothing")
    parser.add_argument("--copy-from", help="bundle id whose beta description and review contact fill in what is missing")
    parser.add_argument("--repo-url", help="repository URL for the copied description links")
    parser.add_argument("--public-group", help="create this external group with a public link if the app has none")
    args = parser.parse_args()
    secret = open(args.key).read()

    def call(method, path, body=None, allow=()):
        now = int(time.time())
        token = jwt.encode({"iss": args.issuer, "iat": now, "exp": now + 600, "aud": "appstoreconnect-v1"},
                           secret, algorithm="ES256", headers={"kid": args.key_id})
        request = urllib.request.Request(
            API + path, method=method, data=json.dumps(body).encode() if body else None,
            headers={"Authorization": f"Bearer {token}", "Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(request, timeout=60) as response:
                return json.loads(response.read() or b"{}")
        except urllib.error.HTTPError as error:
            detail = error.read().decode()
            if error.code in allow:
                print(f"{method} {path}: HTTP {error.code} {json.loads(detail)['errors'][0].get('detail')}")
                return None
            raise SystemExit(f"{method} {path}: HTTP {error.code} {detail}")

    app = call("GET", f"/v1/apps?filter[bundleId]={args.bundle_id}")["data"][0]["id"]
    query = urllib.parse.urlencode({"filter[app]": app, "filter[version]": args.build,
                                    "filter[preReleaseVersion.version]": args.version})
    for _ in range(120):
        found = call("GET", f"/v1/builds?{query}")["data"]
        state = found[0]["attributes"]["processingState"] if found else "NOT_LISTED"
        if state == "VALID":
            break
        if state in ("FAILED", "INVALID"):
            raise SystemExit(f"Build processing {state}")
        time.sleep(30)
    else:
        raise SystemExit(f"Build still {state} after an hour")
    build = found[0]["id"]
    if args.list:
        for path in (f"/v1/apps/{app}/betaGroups", f"/v1/apps/{app}/betaAppLocalizations", f"/v1/apps/{app}/betaAppReviewDetail"):
            data = call("GET", path)["data"]
            for entry in data if isinstance(data, list) else [data]:
                print(entry["type"], {k: ("set" if k.startswith("contact") and v else v) for k, v in entry["attributes"].items()})
        return

    notes = {"whatsNew": args.whats_new}
    existing = call("GET", f"/v1/builds/{build}/betaBuildLocalizations")["data"]
    for entry in existing:
        call("PATCH", f"/v1/betaBuildLocalizations/{entry['id']}",
             {"data": {"type": "betaBuildLocalizations", "id": entry["id"], "attributes": notes}})
    if not existing:
        call("POST", "/v1/betaBuildLocalizations", {"data": {
            "type": "betaBuildLocalizations", "attributes": {"locale": "en-US", **notes},
            "relationships": {"build": {"data": {"type": "builds", "id": build}}}}})

    def external_groups():
        return [g for g in call("GET", f"/v1/apps/{app}/betaGroups")["data"] if not g["attributes"]["isInternalGroup"]]

    if args.copy_from:
        # A new app record has no beta description or review contact: take them from the previous record.
        old = call("GET", f"/v1/apps?filter[bundleId]={args.copy_from}")["data"][0]["id"]
        if not call("GET", f"/v1/apps/{app}/betaAppLocalizations")["data"]:
            for entry in call("GET", f"/v1/apps/{old}/betaAppLocalizations")["data"]:
                values = {k: v for k, v in entry["attributes"].items() if v and k != "tvOsPrivacyPolicy"}
                for name in ("marketingUrl", "privacyPolicyUrl"):
                    if name in values and args.repo_url:
                        values[name] = values[name].replace("https://github.com/Safian/MPCSkinStudio", args.repo_url)
                call("POST", "/v1/betaAppLocalizations", {"data": {
                    "type": "betaAppLocalizations", "attributes": values,
                    "relationships": {"app": {"data": {"type": "apps", "id": app}}}}})
        source = call("GET", f"/v1/apps/{old}/betaAppReviewDetail")["data"]["attributes"]
        target = call("GET", f"/v1/apps/{app}/betaAppReviewDetail")["data"]
        if not target["attributes"]["contactEmail"]:
            call("PATCH", f"/v1/betaAppReviewDetails/{target['id']}", {"data": {
                "type": "betaAppReviewDetails", "id": target["id"],
                "attributes": {k: v for k, v in source.items() if v is not None}}})
    if args.public_group and not external_groups():
        call("POST", "/v1/betaGroups", {"data": {
            "type": "betaGroups", "attributes": {"name": args.public_group, "publicLinkEnabled": True},
            "relationships": {"app": {"data": {"type": "apps", "id": app}}}}})
    for group in external_groups():
        call("POST", f"/v1/betaGroups/{group['id']}/relationships/builds",
             {"data": [{"type": "builds", "id": build}]})
        print("group:", group["attributes"]["name"], group["attributes"].get("publicLink"))
    call("POST", "/v1/betaAppReviewSubmissions", {"data": {
        "type": "betaAppReviewSubmissions",
        "relationships": {"build": {"data": {"type": "builds", "id": build}}}}}, allow=(409, 422))
    detail = call("GET", f"/v1/builds/{build}/buildBetaDetail")["data"]["attributes"]
    print("build", args.version, args.build, "external:", detail["externalBuildState"], "internal:", detail["internalBuildState"])


if __name__ == "__main__":
    main()
