# The frame's compiler: the armv7 Alpine and musl of its rootfs. Keep the
# version with vphoto-frame-linux's build/versions.env (ALPINE_BRANCH), so
# what deploy.sh copies runs on the frame's libc. deploy.sh builds it once.
FROM --platform=linux/arm/v7 alpine:3.22
RUN apk add --no-cache gcc musl-dev linux-headers libdrm-dev make
