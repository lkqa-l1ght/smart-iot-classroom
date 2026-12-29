# syntax=docker/dockerfile:1
FROM python:3.12-slim AS speech
ADD --checksum=sha256:efe5c8494212110471a79befc48c79da679e5b1fc52a4ffb500222ff86d622e5 https://alphacephei.com/vosk/models/vosk-model-small-vn-0.4.zip /tmp/vi.zip
RUN python -m zipfile -e /tmp/vi.zip /models

FROM node:24-slim AS web
WORKDIR /web
RUN npm install --global pnpm@11.25.0
COPY frontend/package.json frontend/pnpm-lock.yaml frontend/pnpm-workspace.yaml ./
RUN pnpm install --frozen-lockfile
COPY frontend/index.html frontend/tsconfig.json frontend/vite.config.ts ./
COPY frontend/src ./src
RUN pnpm build

FROM python:3.12-slim
WORKDIR /srv
RUN apt-get update && apt-get install -y --no-install-recommends libstdc++6
COPY backend/requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY --from=speech /models /opt/models
ENV VOICE_MODEL_DIR=/opt/models/vosk-model-small-vn-0.4
RUN python -c "import os, vosk; vosk.Model(os.environ['VOICE_MODEL_DIR'])"
COPY backend/app ./app
COPY backend/cloud.py .
COPY --from=web /web/dist ./public
CMD ["python", "cloud.py"]
