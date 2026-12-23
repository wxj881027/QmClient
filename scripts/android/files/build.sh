#!/bin/bash

COLOR_RED="\e[1;31m"
COLOR_RESET="\e[0m"

if [ -z ${1+x} ]; then
	printf "${COLOR_RED}%s${COLOR_RESET}\n" "Did not pass APK name to build script"
	exit 1
fi

if [ -z ${2+x} ]; then
	printf "${COLOR_RED}%s${COLOR_RESET}\n" "Did not pass package name to build script"
	exit 1
fi

if [ -z ${3+x} ]; then
	printf "${COLOR_RED}%s${COLOR_RESET}\n" "Did not pass build type to build script: Debug, Release"
	exit 1
fi

APK_BASENAME="$1"
APK_PACKAGE_NAME="$2"
APK_BUILD_TYPE="$3"

if [[ "${APK_BUILD_TYPE}" == "Debug" ]]; then
	RELEASE_TYPE_NAME=debug
elif [[ "${APK_BUILD_TYPE}" == "Release" ]]; then
	RELEASE_TYPE_NAME=release
else
	printf "${COLOR_RED}%s${COLOR_RESET}\n" "Did not pass build type to build script: Debug, Release"
	exit 1
fi

APK_PACKAGE_FOLDER=$(echo "$APK_PACKAGE_NAME" | sed 's/\./\//g')

sed -i "s/DDNet/${APK_BASENAME}/g" settings.gradle

sed -i "s/org.ddnet.client/${APK_PACKAGE_NAME}/g" build.gradle

TW_KEY_NAME_ESCAPED=$(echo "$TW_KEY_NAME" | sed 's/\//\\\//g')
TW_KEY_PW_ESCAPED=$(echo "$TW_KEY_PW" | sed 's/\//\\\//g')
TW_KEY_ALIAS_ESCAPED=$(echo "$TW_KEY_ALIAS" | sed 's/\//\\\//g')

sed -i "s/TW_KEY_NAME/${TW_KEY_NAME_ESCAPED}/g" build.gradle
sed -i "s/TW_KEY_PW/${TW_KEY_PW_ESCAPED}/g" build.gradle
sed -i "s/TW_KEY_ALIAS/${TW_KEY_ALIAS_ESCAPED}/g" build.gradle

sed -i "s/TW_VERSION_CODE/${TW_VERSION_CODE}/g" build.gradle
sed -i "s/TW_VERSION_NAME/${TW_VERSION_NAME}/g" build.gradle

for f in src/main/res/values*; do
	sed -i "s/DDNet/${APK_BASENAME}/g" "$f/strings.xml"
	if [[ -n "${QM_ANDROID_APP_LABEL:-}" ]]; then
		sed -i -E "s|<string name=\"app_name\">[^<]*</string>|<string name=\"app_name\">${QM_ANDROID_APP_LABEL}</string>|" "$f/strings.xml"
	fi
done

sed -i "s/org.ddnet.client/${APK_PACKAGE_NAME}/g" src/main/res/xml/shortcuts.xml

sed -i "s/\"DDNet\"/\"${APK_BASENAME}\"/g" src/main/AndroidManifest.xml
sed -i "s/org.ddnet.client/${APK_PACKAGE_NAME}/g" src/main/AndroidManifest.xml

if [ "${APK_PACKAGE_FOLDER}" != "org/ddnet/client" ]; then
	rm -R -f src/main/java/"${APK_PACKAGE_FOLDER}"
	mkdir -p src/main/java/"${APK_PACKAGE_FOLDER%/*}"
	mv src/main/java/org/ddnet/client src/main/java/"${APK_PACKAGE_FOLDER}"
fi

sed -i "s/org.ddnet.client/${APK_PACKAGE_NAME}/g" src/main/java/"${APK_PACKAGE_FOLDER}"/*.java
sed -i "s/org.ddnet.client/${APK_PACKAGE_NAME}/g" proguard-rules.pro

# Disable HID manager as we compile SDL without hidapi and libusb support
sed -i "s/mHIDDeviceManager = HIDDeviceManager.acquire(this);/mHIDDeviceManager=null;/g" src/main/java/org/libsdl/app/SDLActivity.java

if [[ "${APK_BUILD_TYPE}" == "Debug" ]]; then
	sed -i "s/android.enableR8.fullMode=true/android.enableR8.fullMode=false/g" gradle.properties
fi

function build_gradle() {
	./gradlew --warning-mode all "$1"
}

if [[ "${APK_BUILD_TYPE}" == "Debug" ]]; then
	build_gradle builddebug
	build_gradle assembleDebug
else
	build_gradle buildrelease
	build_gradle assembleRelease
fi

APK_DIR="build/outputs/apk/${RELEASE_TYPE_NAME}"
find_apk() {
	find "$APK_DIR" -maxdepth 1 -type f -name "*${1}*.apk" | head -n 1
}

UNIVERSAL_APK="$(find_apk universal)"
if [ -z "${UNIVERSAL_APK}" ]; then
	UNIVERSAL_APK="${APK_DIR}/${APK_BASENAME}-${RELEASE_TYPE_NAME}.apk"
fi
if [ ! -f "${UNIVERSAL_APK}" ]; then
	echo "Universal APK not found under ${APK_DIR}"
	ls -lah "${APK_DIR}" || true
	exit 1
fi
cp "${UNIVERSAL_APK}" "${APK_BASENAME}.apk"

for ABI in arm64-v8a armeabi-v7a; do
	SPLIT_APK="$(find_apk "${ABI}")"
	if [ -n "${SPLIT_APK}" ]; then
		cp "${SPLIT_APK}" "${APK_BASENAME}-${ABI}.apk"
	fi
done

if [[ "${APK_BUILD_TYPE}" == "Release" ]]; then
	build_gradle bundleRelease
	cp build/outputs/bundle/"$RELEASE_TYPE_NAME"/"$APK_BASENAME"-"$RELEASE_TYPE_NAME".aab "$APK_BASENAME".aab
fi
