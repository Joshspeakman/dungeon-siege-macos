# Crash report service

The app's **Send report** button posts a report here, and this service files it as a GitHub issue labelled `crash`. The
GitHub key stays with the service, so none is in the app and players need no GitHub account.

It is one file, `worker.js`, for Cloudflare Workers. It stores and logs nothing. The sender's network address is used
only for the limit of 5 reports a minute. A crash in the same function as an open issue is added to that issue as a
comment. At most 40 new issues a day are opened for a game. Reports longer than an issue allows go on in comments.

## Setup

1. **GitHub App.** Under Settings, Developer settings, GitHub Apps, choose New GitHub App. Turn the webhook off, give it
   the repository permission Issues: Read and write and nothing else, and allow it on this account only. Note the App ID,
   generate a private key, and install the app on the game's repository only. The number at the end of the installation
   page's address is the installation ID.
2. **Key format.** `openssl pkcs8 -topk8 -nocrypt -in downloaded.pem -out key.pem`
3. **Service.** In this folder, with a Cloudflare account:

   ```
   npx wrangler deploy
   npx wrangler secret put GITHUB_APP_ID
   npx wrangler secret put GITHUB_INSTALLATION_ID
   npx wrangler secret put GITHUB_PRIVATE_KEY < key.pem
   ```

   The address it prints ends in the account's `workers.dev` name, which is public once it is in the app: choose a
   neutral one in the Cloudflare dashboard first.
4. **App.** Set `CRASHLOG_RELAY` in `recomp/host/main.m` to that address. While it is empty, Send report opens the GitHub
   issue page in the browser instead, and the app does the same when the service can't be reached.
5. Delete both key files.

Another game: add it to `GAMES` in `worker.js` and install the GitHub App on its repository.

Tests: `node recomp/tests/crash_relay_test.mjs` (a stand-in for GitHub; nothing is sent).
