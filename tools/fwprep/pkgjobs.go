// SPDX-License-Identifier: GPL-3.0-or-later

package main

// Legacy package launchd cache cleanup.
//
// Earlier builds copied /var/jb/Library/LaunchDaemons/*.plist statically into
// /System/Library/xpc/launchd.plist under synthetic /System/Library/LaunchDaemons/dev.idroid.package.*
// keys and maintained a static tweak-daemons list. That caused package upgrades and
// `launchctl bootout` calls targeting real plist paths to miss the synthetic cache keys.
//
// Package LaunchDaemons are now loaded dynamically at runtime by idroid-daemon under
// each plist's real path (matching vphone-cli's vphoned), and tweak loading is owned by
// launchdhook-idroid.dylib + SystemHook-idroid.dylib. fwprep now only cleans up stale
// synthetic entries left in launchd.plist or tweak-daemons by earlier versions.

import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"strings"

	"github.com/blacktop/go-plist"
)

const (
	packageJobKey    = "/System/Library/LaunchDaemons/dev.idroid.package."
	tweakDaemonsPath = "System/Library/Caches/idroid/tweak-daemons"
)

func isPackageJobKey(key string) bool {
	return strings.HasPrefix(key, packageJobKey)
}

// syncPackageJobs removes any legacy synthetic dev.idroid.package.* entries from
// /System/Library/xpc/launchd.plist. Package daemons are loaded dynamically by
// idroid-daemon under their real paths instead of statically cached here.
func syncPackageJobs(root string, _ bool) error {
	cachePath := filepath.Join(root, "System/Library/xpc/launchd.plist")
	raw, err := os.ReadFile(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	if !bytes.Contains(raw, []byte(packageJobKey)) && !bytes.Contains(raw, utf16BE(packageJobKey)) {
		return nil
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return fmt.Errorf("unmarshal launchd.plist: %w", err)
	}
	lds, ok := doc["LaunchDaemons"].(map[string]any)
	if !ok {
		return fmt.Errorf("launchd.plist has no LaunchDaemons")
	}
	changed := false
	for key := range lds {
		if isPackageJobKey(key) {
			delete(lds, key)
			changed = true
		}
	}
	if !changed {
		return nil
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	return writeLaunchdCache(cachePath, out)
}

func utf16BE(ascii string) []byte {
	out := make([]byte, 0, 2*len(ascii))
	for i := 0; i < len(ascii); i++ {
		out = append(out, 0, ascii[i])
	}
	return out
}

func packageJobFile(key string) string {
	return strings.TrimPrefix(key, packageJobKey)
}

func ownerOf(owner, label string) string {
	if owner == label {
		return "the system"
	}
	return owner
}

func machServices(job map[string]any) map[string]any {
	services, _ := job["MachServices"].(map[string]any)
	return services
}

// The daemons tweaks ask to be loaded into. A tweak is a library in
// /var/jb/usr/lib/TweakInject with a property list beside it whose Filter says where it
// goes: Bundles (SpringBoard and the apps, where ikernel loads the injector anyway) or
// Executables, by name. Those names are listed here before the boot, one a line, for
// ikernel (proc.cpp, load_tweak_daemons): it has no reader of property lists, and loads the
// injector into no daemon that no tweak asks for.
const tweakDaemonsPath = "System/Library/Caches/idroid/tweak-daemons"

// As many as ikernel keeps, of names as long as it keeps.
const (
	tweakDaemonsMax     = 64
	tweakDaemonNameSize = 48
)

func isGlobalTweakBundle(id string) bool {
	switch id {
	case "*", "com.apple.UIKit", "com.apple.Foundation", "com.apple.CoreFoundation",
		"com.apple.Security", "com.apple.CoreGraphics":
		return true
	default:
		return false
	}
}

func tweakDaemons(root string) []string {
	seen := map[string]bool{}
	injectAll := false
	jbRoots := []string{filepath.Join(root, "private/var/jb")}
	if matches, err := filepath.Glob(filepath.Join(root, "private/var/containers/Bundle/Application/.jbroot-*")); err == nil {
		jbRoots = append(jbRoots, matches...)
	}
	for _, jbRoot := range jbRoots {
		for _, sub := range []string{"usr/lib/TweakInject", "Library/MobileSubstrate/DynamicLibraries"} {
			dir := filepath.Join(jbRoot, sub)
			entries, err := os.ReadDir(dir) // (the second is a link to the first where the app has made it one)
			if err != nil {
				continue
			}
			for _, e := range entries {
				name, ok := strings.CutSuffix(e.Name(), ".plist")
				if !ok {
					continue
				}
				if _, err := os.Stat(filepath.Join(dir, name+".dylib")); err != nil {
					continue
				}
				st, err := os.Lstat(filepath.Join(dir, e.Name()))
				if err != nil || !st.Mode().IsRegular() || st.Size() > packageJobMaxSize {
					continue
				}
				raw, err := os.ReadFile(filepath.Join(dir, e.Name()))
				if err != nil {
					continue
				}
				var doc map[string]any
				if _, err := plist.Unmarshal(raw, &doc); err != nil {
					fmt.Printf("tweak %s: its filter is not a property list: %v\n", name, err)
					continue
				}
				filter, _ := doc["Filter"].(map[string]any)
				executables, _ := filter["Executables"].([]any)
				bundles, _ := filter["Bundles"].([]any)
				classes, _ := filter["Classes"].([]any)
				if len(filter) == 0 || len(classes) > 0 {
					fmt.Printf("tweak %s: requests global app injection\n", name)
					injectAll = true
				}
				for _, x := range bundles {
					b, _ := x.(string)
					if b == "" {
						continue
					}
					if isGlobalTweakBundle(b) {
						fmt.Printf("tweak %s: requests global bundle %s\n", name, b)
						injectAll = true
					} else if strings.EqualFold(b, "com.apple.springboard") {
						if !seen["SpringBoard"] {
							fmt.Printf("tweak %s: asks for SpringBoard\n", name)
						}
						seen["SpringBoard"] = true
					}
				}
				for _, x := range executables {
					exe, _ := x.(string)
					if exe == "" || strings.ContainsAny(exe, "/\n\r\x00") || len(exe) >= tweakDaemonNameSize ||
						exe == "launchd" || strings.HasPrefix(exe, "idroid-") {
						continue
					}
					if !seen[exe] {
						fmt.Printf("tweak %s: asks for %s\n", name, exe)
					}
					seen[exe] = true
				}
			}
		}
	}
	names := make([]string, 0, len(seen)+1)
	if injectAll {
		names = append(names, "*")
	}
	rest := make([]string, 0, len(seen))
	for name := range seen {
		rest = append(rest, name)
	}
	sort.Strings(rest)
	if len(rest) > tweakDaemonsMax {
		fmt.Printf("tweaks ask for %d daemons: only the first %d are listed\n", len(rest), tweakDaemonsMax)
		rest = rest[:tweakDaemonsMax]
	}
	names = append(names, rest...)
	return names
}

// syncTweakDaemons writes that list (enable), or removes it.
func syncTweakDaemons(root string, enable bool) error {
	path := filepath.Join(root, tweakDaemonsPath)
	var want []byte
	if enable {
		if names := tweakDaemons(root); len(names) > 0 {
			want = []byte(strings.Join(names, "\n") + "\n")
		}
	}
	have, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	if string(have) == string(want) && (err == nil) == (want != nil) {
		return nil
	}
	if want == nil {
		if err := os.Remove(path); os.IsNotExist(err) {
			return nil
		} else {
			return err
		}
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	return writeFileAtomic(path, want)
}
