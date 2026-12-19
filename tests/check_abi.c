// tests/check_abi.c — runtime spot-check of the libairspy struct ABI hack.
//
// airspy_tcp.c reaches libairspy's libusb_device_handle via
//     *((_int64 *)dev + 1)
// because struct airspy_device is opaque (the public header only forward-
// declares it, so there is no accessor for the handle). That cast relies on
// libairspy keeping the handle at a fixed offset — the second 8-byte word —
// in its internal struct layout.
//
// This probe opens a device, extracts the handle the same way tcp_libusb_handle()
// does, and verifies it is a real libusb handle for the Airspy (vendor 0x1d50).
// If libairspy ever changes the struct airspy_device layout, the offset is
// wrong and this check fails.
//
// Requires a connected Airspy; exits 0 (skip) when none is present.
#include <libairspy/airspy.h>
#include <libusb-1.0/libusb.h>
#include <stdint.h>
#include <stdio.h>

#define AIRSPY_VENDOR_ID 0x1d50 /* Cypress / Edgekick (Airspy) */

int main(void)
{
	struct airspy_device *dev = NULL;
	int r = airspy_open(&dev);
	if (r != AIRSPY_SUCCESS) {
		printf("check-abi: no Airspy device openable (airspy_open: %d); skipping\n", r);
		return 0;
	}

	// airspy_open() initialised libusb internally. Extract the handle exactly
	// as airspy_tcp.c's tcp_libusb_handle() does.
	libusb_device_handle *devh = (libusb_device_handle *)(*((int64_t *)dev + 1));

	libusb_device *usbdev = libusb_get_device(devh);
	if (usbdev == NULL) {
		fprintf(stderr,
			"check-abi: ABI MISMATCH - extracted handle is not a valid libusb "
			"handle. libairspy's struct airspy_device layout may have changed; "
			"re-verify the offset in tcp_libusb_handle().\n");
		airspy_close(dev);
		return 1;
	}

	struct libusb_device_descriptor desc;
	int lr = libusb_get_device_descriptor(usbdev, &desc);
	if (lr != 0) {
		fprintf(stderr,
			"check-abi: ABI MISMATCH - libusb_get_device_descriptor failed "
			"(%d) on the extracted handle. libairspy's struct airspy_device "
			"layout may have changed.\n", lr);
		airspy_close(dev);
		return 1;
	}

	if (desc.idVendor != AIRSPY_VENDOR_ID) {
		fprintf(stderr,
			"check-abi: ABI MISMATCH - extracted handle points to vendor "
			"0x%04x, expected 0x%04x (Airspy). libairspy's struct "
			"airspy_device layout may have changed.\n",
			desc.idVendor, AIRSPY_VENDOR_ID);
		airspy_close(dev);
		return 1;
	}

	printf("check-abi: OK - extracted libusb handle is valid "
	       "(vendor 0x%04x, product 0x%04x)\n",
	       desc.idVendor, desc.idProduct);

	airspy_close(dev);
	return 0;
}