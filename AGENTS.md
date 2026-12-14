# Repository privacy rules

Keep private material out of Git, including intermediate commits, commit
messages, author and committer metadata, trailers, branch names and tags.

- Keep the entire 5D4 research archive, private evidence, roadmaps, plans,
  TODO documents, conversation exports and personal notes outside history.
  Do not link to unpublished material from tracked files.
- Never commit personal names or account details from a workstation, personal
  email addresses, home or mount paths, interpreter locations, environment
  directories, credentials, serial numbers, location data or device IDs.
  Use privacy-preserving Git identities. Retain required public authorship,
  license notices and verified upstream repository URLs and revisions.
- Exclude camera logs and excerpts, diagnostic transcripts, identifiable
  filenames, private measurements and capture hashes, card inventories,
  photos, video, audio, RAW files, firmware images, ROM, RAM and EEPROM dumps,
  builds, backups, archives and generated binary payloads. This includes
  data disguised as text, hex, base64, C arrays, screenshots or fixtures.
- Use synthetic test inputs and portable paths. Supply external inputs and
  trusted reference digests explicitly at runtime. Keep private fixtures
  and build products outside tracked files. Document only reproducible
  behavior and validation limits, without personal evidence.

Stage explicit paths. Before committing, inspect the staged diff, filenames,
binary changes, message and Git identities. Before pushing, check every
outgoing commit, including files later removed. Ignore rules do not protect
tracked content or old commits. If private material entered history, stop
publication and remove it from all affected outgoing revisions first.
