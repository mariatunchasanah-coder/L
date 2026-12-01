cmake_minimum_required(VERSION 3.20)

project(
    battleweaponps1
    LANGUAGES    C CXX ASM
    VERSION      1.0.0
    DESCRIPTION  "Battle Weapon - lane defense bergaya Battle Cats untuk PS1"
)

psn00bsdk_add_executable(battleweapon GPREL main.c)
psn00bsdk_add_cd_image(iso battleweapon iso.xml DEPENDS battleweapon ${PROJECT_SOURCE_DIR}/system.cnf)
