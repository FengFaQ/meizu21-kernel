#!/bin/sh
# Fetch the exact public sources for qca_cld3_kiwi_v2 and lay them out the way the
# ROM was built (see SOURCE.json).  Run inside the build container:
#
#   docker exec mz21-ack1 /bin/sh /work/fetch_wlan_src.sh
#
# Result:
#   /work/vendor/qcom/opensource/wlan/qcacld-3.0      @ 26e5cdc (github meizu fork)
#   /work/vendor/qcom/opensource/wlan/qca-wifi-host-cmn @ 57bb4a3 (CLO)
#   /work/vendor/qcom/opensource/wlan/fw-api           @ 305c3a1 (CLO)
#   /work/vendor/qcom/opensource/wlan/platform         @ 7df491c (github meizu fork)
#   qcacld-3.0/cmn -> ../qca-wifi-host-cmn, qcacld-3.0/api -> ../fw-api
#   /work/vendor/qcom/opensource/dataipa -> /work/vendor/vendor_qcom_opensource_dataipa
#
# Nothing is written outside /work/vendor/qcom/opensource.
set -e
BASE=/work/vendor/qcom/opensource/wlan
mkdir -p "$BASE"
cd "$BASE"

clone_at() {
    url=$1; dir=$2; rev=$3
    if [ -d "$dir/.git" ]; then
        git -C "$dir" fetch -q origin "$rev" || true
    else
        git init -q "$dir"
        git -C "$dir" remote add origin "$url"
        git -C "$dir" fetch -q --depth 1 origin "$rev" || git -C "$dir" fetch -q origin
    fi
    git -C "$dir" checkout -q "$rev" 2>/dev/null || git -C "$dir" checkout -q FETCH_HEAD
}

clone_at https://github.com/meizu-8650-kernel/vendor_qcom_opensource_wlan_qcacld-3.0 \
         qcacld-3.0 26e5cdcac473923649df458a89161e66b1551e0e
clone_at https://git.codelinaro.org/clo/la/platform/vendor/qcom-opensource/wlan/qca-wifi-host-cmn \
         qca-wifi-host-cmn 57bb4a31c46a93ce6b05a66eadd856cc336ac5ae
clone_at https://git.codelinaro.org/clo/la/platform/vendor/qcom-opensource/wlan/fw-api \
         fw-api 305c3a1f8665ab35f6f09e83f533dfef5974cb3f
clone_at https://github.com/meizu-8650-kernel/vendor_qcom_opensource_wlan_platform \
         platform 7df491cb7bba89ccf5c5a52950314d07d3bb3d3f

ln -sfn ../qca-wifi-host-cmn qcacld-3.0/cmn
ln -sfn ../fw-api            qcacld-3.0/api

[ -e /work/vendor/qcom/opensource/dataipa ] || \
    ln -s /work/vendor/vendor_qcom_opensource_dataipa /work/vendor/qcom/opensource/dataipa
echo "sources ready under $BASE"
