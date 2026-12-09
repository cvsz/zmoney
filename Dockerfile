# Template placeholder only. Generated projects must replace this file with a
# stack-specific base image, dependencies, non-root user, health check, and
# runtime command before enabling container delivery.
ARG PROJECT_BASE_IMAGE
FROM ${PROJECT_BASE_IMAGE}
