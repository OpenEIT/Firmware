EIT Firmware
============

Following along with this o3 thread: https://chatgpt.com/c/6838aef1-7b1c-8009-a2f1-72db8029bb8b

1. brew install gcc-arm-embedded innoextract
2. Go to https://www.analog.com/en/lp/001/aducm350-design-resources.html and download the
   ADuCM350 design documentation, SDK, and evaluation kit. I've put these all in downloads.
3. [Segger Embedded Studio](https://www.segger.com)
4. In Tools/Options/Build, add an `ARMGCCDIR=/opt/homebrew/bin` global macro.
5. Install these packages in Segger Embedded Studio, via "Tools/Package Manager":
   CMSIS-CORE, CMSIS-DSP, and the associated documentation and support packages.
6. Memory map Claude conversation: https://claude.ai/chat/fa8833dd-5649-4074-a56e-d8c058a6de66
7. Install the latest J-link software and drivers. https://formulae.brew.sh/cask/segger-jlink

Brainstorming for flashing failures
1. There's no checksum defined in flash.ld file, but there is in the .icf file.
2. Heap seems too low in mkld? `__STACKSIZE__=1024;__STACKSIZE_PROCESS__=0;__HEAPSIZE__=1024`
3. init_core is called by IAR, but not in this version.
4. __iar_init_core needs to be called, but isn't due to ifdefs.
