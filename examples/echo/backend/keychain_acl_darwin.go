// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

//go:build darwin && cgo

package main

/*
#cgo LDFLAGS: -framework CoreFoundation -framework Security
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	PIGEON_KC_ACCESS_USER_PRESENCE = 1,
	PIGEON_KC_ACCESS_BIOMETRY_CURRENT_SET = 2
};

static SecAccessControlCreateFlags pigeon_kc_flags(int access_flag) {
	switch (access_flag) {
	case PIGEON_KC_ACCESS_USER_PRESENCE:
		return kSecAccessControlUserPresence;
	case PIGEON_KC_ACCESS_BIOMETRY_CURRENT_SET:
		return kSecAccessControlBiometryCurrentSet;
	default:
		return 0;
	}
}

static SecAccessControlRef pigeon_kc_create_acl(int access_flag, CFErrorRef *outErr) {
	SecAccessControlCreateFlags flags = pigeon_kc_flags(access_flag);
	if (flags == 0) {
		return NULL;
	}
	return SecAccessControlCreateWithFlags(
		kCFAllocatorDefault,
		kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
		flags,
		outErr);
}

static OSStatus pigeon_kc_probe_acl(int access_flag) {
	CFErrorRef err = NULL;
	SecAccessControlRef acl = pigeon_kc_create_acl(access_flag, &err);
	if (acl == NULL) {
		if (err) CFRelease(err);
		return errSecParam;
	}
	CFRelease(acl);
	return errSecSuccess;
}

static void pigeon_kc_cf_error(CFErrorRef err, char *errbuf, size_t errbuf_len) {
	if (errbuf == NULL || errbuf_len == 0) return;
	if (err == NULL) {
		snprintf(errbuf, errbuf_len, "SecAccessControlCreateWithFlags failed");
		return;
	}
	CFStringRef desc = CFErrorCopyDescription(err);
	if (desc) {
		if (!CFStringGetCString(desc, errbuf, (CFIndex)errbuf_len, kCFStringEncodingUTF8)) {
			snprintf(errbuf, errbuf_len, "SecAccessControlCreateWithFlags failed");
		}
		CFRelease(desc);
	} else {
		snprintf(errbuf, errbuf_len, "SecAccessControlCreateWithFlags failed");
	}
}

static OSStatus pigeon_kc_add_acl(
	const char *service,
	const char *account,
	const char *label,
	const uint8_t *data,
	size_t data_len,
	int access_flag,
	char *errbuf,
	size_t errbuf_len
) {
	CFErrorRef error = NULL;
	SecAccessControlRef acl = pigeon_kc_create_acl(access_flag, &error);
	if (acl == NULL) {
		pigeon_kc_cf_error(error, errbuf, errbuf_len);
		if (error) CFRelease(error);
		return errSecParam;
	}

	CFStringRef cfService = CFStringCreateWithCString(NULL, service, kCFStringEncodingUTF8);
	CFStringRef cfAccount = CFStringCreateWithCString(NULL, account, kCFStringEncodingUTF8);
	CFStringRef cfLabel = CFStringCreateWithCString(NULL, label, kCFStringEncodingUTF8);
	CFDataRef cfData = CFDataCreate(NULL, data, (CFIndex)data_len);
	if (!cfService || !cfAccount || !cfLabel || !cfData) {
		if (cfService) CFRelease(cfService);
		if (cfAccount) CFRelease(cfAccount);
		if (cfLabel) CFRelease(cfLabel);
		if (cfData) CFRelease(cfData);
		CFRelease(acl);
		if (errbuf && errbuf_len) snprintf(errbuf, errbuf_len, "CFString/CFData create failed");
		return errSecParam;
	}

	const void *keys[] = {
		kSecClass,
		kSecAttrService,
		kSecAttrAccount,
		kSecAttrLabel,
		kSecValueData,
		kSecAttrAccessControl,
		kSecAttrSynchronizable,
	};
	const void *vals[] = {
		kSecClassGenericPassword,
		cfService,
		cfAccount,
		cfLabel,
		cfData,
		acl,
		kCFBooleanFalse,
	};
	CFDictionaryRef dict = CFDictionaryCreate(
		kCFAllocatorDefault, keys, vals, 7,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus st = SecItemAdd(dict, NULL);
	CFRelease(dict);
	CFRelease(cfService);
	CFRelease(cfAccount);
	CFRelease(cfLabel);
	CFRelease(cfData);
	CFRelease(acl);
	if (st != errSecSuccess && errbuf && errbuf_len) {
		snprintf(errbuf, errbuf_len, "SecItemAdd OSStatus=%d", (int)st);
	}
	return st;
}
*/
import "C"

import (
	"fmt"
	"unsafe"
)

// keychainAccess is an optional SecAccessControl policy applied when
// storing a new identity. accessNone (the default) keeps
// kSecAttrAccessible=WhenUnlocked with no user-presence prompt so
// non-interactive and CI hosts keep working.
type keychainAccess int

const (
	accessNone keychainAccess = iota
	accessUserPresence
	accessBiometryCurrentSet
)

func accessFlag(access keychainAccess) (C.int, error) {
	switch access {
	case accessUserPresence:
		return C.PIGEON_KC_ACCESS_USER_PRESENCE, nil
	case accessBiometryCurrentSet:
		return C.PIGEON_KC_ACCESS_BIOMETRY_CURRENT_SET, nil
	default:
		return 0, fmt.Errorf("keychain access %d is not an ACL policy", access)
	}
}

// probeAccessControl creates and immediately releases a SecAccessControl
// for the given opt-in policy. It does not write a Keychain item, so it
// never prompts. Used by tests and as a cheap "can we even make this ACL"
// check.
func probeAccessControl(access keychainAccess) error {
	flag, err := accessFlag(access)
	if err != nil {
		return err
	}
	st := C.pigeon_kc_probe_acl(flag)
	if st != 0 {
		return fmt.Errorf("SecAccessControlCreateWithFlags: OSStatus=%d", int(st))
	}
	return nil
}

func keychainAddWithAccessControl(service, account, label string, data []byte, access keychainAccess) error {
	flag, err := accessFlag(access)
	if err != nil {
		return err
	}
	cservice := C.CString(service)
	caccount := C.CString(account)
	clabel := C.CString(label)
	defer C.free(unsafe.Pointer(cservice))
	defer C.free(unsafe.Pointer(caccount))
	defer C.free(unsafe.Pointer(clabel))

	var errbuf [256]C.char
	var dataPtr *C.uint8_t
	if len(data) > 0 {
		dataPtr = (*C.uint8_t)(unsafe.Pointer(&data[0]))
	}
	st := C.pigeon_kc_add_acl(
		cservice, caccount, clabel,
		dataPtr, C.size_t(len(data)),
		flag,
		&errbuf[0], C.size_t(len(errbuf)),
	)
	if st != 0 {
		msg := C.GoString(&errbuf[0])
		if msg == "" {
			msg = fmt.Sprintf("OSStatus=%d", int(st))
		}
		return fmt.Errorf("keychain add (acl): %s", msg)
	}
	return nil
}
