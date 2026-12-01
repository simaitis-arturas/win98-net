# miidevs2h.awk - makes miidevs.h, which the PHY drivers include, from
# FreeBSD's list of PHYs (freebsd/dev/mii/miidevs), as FreeBSD's build does
# with its own script (sys/tools/miidevs2h.awk, which this is not a copy of).
#   oui NAME 0xXXXXXX description     -> MII_OUI_NAME
#   model OUI MODEL 0xXXXX description -> MII_MODEL_OUI_MODEL, MII_STR_OUI_MODEL
BEGIN { print "/* made by tools/miidevs2h.awk from freebsd/dev/mii/miidevs: do not edit */" }
$1 == "oui" && NF >= 3 { printf "#define MII_OUI_%s %s\n", $2, $3 }
$1 == "model" && NF >= 4 {
    text = ""
    for (i = 5; i <= NF; i++) text = text (i > 5 ? " " : "") $i
    printf "#define MII_MODEL_%s_%s %s\n", $2, $3, $4
    printf "#define MII_STR_%s_%s \"%s\"\n", $2, $3, text
}
