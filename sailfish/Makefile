# Built inside the Sailfish SDK engine by ../scripts/build-sailfish.sh.
all: rawfish-ir-cli

rawfish-ir-cli: rawfish-ir.c controller.c controller.h ctl_exposure.c ctl_exposure.h ctl_focus.c ctl_focus.h ctl_view.c ctl_view.h ctl_shoot.c ctl_shoot.h yuvjpeg.c yuvjpeg.h yuvproc.c yuvproc.h lensfix.c lensfix.h lut3d.c lut3d.h looks.c looks.h super8.c super8.h leaks.c leaks.h tones.c tones.h grain.c grain.h colourfix.c colourfix.h adjust.c adjust.h rolapoid.c rolapoid.h rolapoid_photo.c rolapoid_photo.h rolapoid_card.h rolapoid_surface.h ../android/adjust.h ../android/lensdist.h ../android/viewfield.h ../android/exifwrite.c ../android/exifwrite.h ../android/yuvframe.h ../rawfish-ir-version.h
	$(CC) -std=c11 -O2 -g -Wall -Wextra -o $@ rawfish-ir.c controller.c ctl_exposure.c ctl_focus.c ctl_view.c ctl_shoot.c yuvjpeg.c yuvproc.c lensfix.c lut3d.c looks.c super8.c leaks.c tones.c grain.c colourfix.c adjust.c rolapoid.c rolapoid_photo.c ../android/exifwrite.c -ldl -lpthread -lm -ljpeg

clean:
	rm -f rawfish-ir-cli

.PHONY: all clean
