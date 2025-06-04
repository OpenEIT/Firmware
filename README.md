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