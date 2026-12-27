# Making the GitHub key for the updater

The DS2-Freecam repository is private, so GitHub only hands its builds to someone with a key.
The updater asks for the key once and keeps it encrypted for your Windows user, in
`%LOCALAPPDATA%\ds2-freecam\github-key.bin`. The key below can only read this one repository.

1. Open <https://github.com/settings/personal-access-tokens/new> (signed in to GitHub).
2. **Token name**: `DS2 Freecam updater`.
3. **Expiration**: pick the longest option offered. When it expires, the updater says the key
   was refused; make a new one the same way.
4. **Repository access**: choose **Only select repositories**, then pick `JeanSansTerre/DS2-Freecam`.
5. **Permissions**: open **Repository permissions**, find **Contents** and set it to **Read-only**.
   Leave everything else as it is. (GitHub adds Metadata: Read-only by itself.)
6. Press **Generate token**, then copy the key it shows (it starts with `github_pat_`).
   GitHub shows it only once.
7. In the updater, paste the key in the box, press **Save key**, then **Update**.
