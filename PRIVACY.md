# Y4hrware Privacy Notice

**Last updated: October 12, 2026**

## Who is responsible

Yasuo (Y4hrware) is responsible for the Y4hrware application and related
services. For privacy questions or requests, contact **@y4hr** through the
official [Y4hrware Discord](https://discord.gg/unboundbf).

## Discord sign-in

Sign-in uses your Discord account ID and current username to create or restore
your Y4hrware account. The service checks whether the account belongs to the
configured Y4hrware Discord server. Discord roles are not imported or used to
grant application permissions. New accounts start with the application role
`member`. The app does not bind Discord accounts to a device HWID; older
license records may still contain historical key/HWID fields.

## Information handled

Service records may include your Discord account ID, username, application
role, activation and activity timestamps, app version, enabled modules, and
the latest diagnostic error. Older license records may still retain their
historical key and device identifier (HWID); these are not used for new
Discord sign-ins. An email address is not required.

For abuse prevention, the API uses your connection IP to enforce request
limits. Persistent rate-limit records contain a SHA-256 hash of the IP rather
than the raw address and are removed after 7 days. Infrastructure providers
may separately process connection information in their operational logs.

If you submit an anti-cheat scan, the app scans locally on your Windows
device. It sends detected-item metadata, allowed file hashes, scan statistics
and a sanitized scan status/error; it does not upload copies of your files or
a complete file listing. Scan reports are retained for 90 days.

## Usage leaderboard

When you use Y4hrware or Y4hrware Clips while signed in, the service records
daily aggregate activity for each app: active days, estimated active minutes,
successful Fast Flag applications and macro launches in Y4hrware, and replay
saves, clip imports and shares in Y4hrware Clips. The username attached to
your license and these totals appear on the in-app 7-day and 30-day leaderboards,
which are visible to signed-in users. Time is inferred from periodic license
heartbeats; it is not a precise measure of interaction time. Daily scoring
limits prevent prolonged open windows or repeated actions from dominating.

The leaderboard does not collect clip names, video, macro contents, or the
files you manage. Daily activity totals are automatically deleted after 90
days. To request removal of your leaderboard data or username, contact
**@y4hr** through the official Discord.

## Anti-cheat scans

The scan can inspect Amcache data and executable files on local drives to
identify configured detections. It is not started automatically for any role.
Review the in-app confirmation and Windows Administrator prompt before
starting a scan manually.

## Clips and other content

When you choose to share a clip, its video is uploaded to Cloudinary and a
public share link is created. Anyone with that link may be able to view the
clip. Use **Stop sharing** in Clip Manager to remove the hosted video and
disable its link, or contact support if you cannot access the app.

Shared presets, macros and other published content remain available until you
delete or unpublish them, an administrator removes them, or moderation
requires removal. Unshared local clips stay on your device under your control.

## How information is used and service providers

Records are used to activate licenses, enforce role-based features, operate
the service, prevent abuse, troubleshoot failures, moderate shared content
and administer releases.

The API is deployed through Vercel and uses a PostgreSQL service configured by
the operator. Cloudinary processes clips you choose to share. The app loads
its default background image from Pinterest's image CDN; Pinterest may receive
network request information when the image is requested. This image is not
bundled with Y4hrware, and an existing custom background remains unchanged.
The informational website loads fonts from Google Fonts. The exact database
provider, processing regions and provider-side logging/backup periods depend
on the active deployment; contact @y4hr for current details.

Support is provided through Discord and is subject to Discord's own privacy
terms.

## Retention and deletion

When an administrator deletes a license, it is revoked and hidden
immediately. The account/license record is retained for up to 90 days after
deletion, then purged. Anti-cheat reports are purged after 90 days;
usage activity totals after 90 days; administrative audit logs after 12 months;
hashed rate-limit records after 7 days.

Shared clips remain hosted until you stop sharing, an administrator removes
them, or moderation requires removal. Account deletion also removes that
license's shared clips from Cloudinary before the deletion is confirmed. If
the media provider cannot confirm removal, the request fails visibly and can
be retried.

Administrative backups are manually exported files outside the live service.
A downloaded backup cannot be erased by the service; whoever controls that
copy must delete it. Fresh exports exclude deleted license records.

## Your choices and requests

You can stop sharing clips in Clip Manager and remove content you published
where the relevant controls are available. To request access, correction or
deletion of information associated with your license, contact **@y4hr** on the
official Discord server. We may need enough information to verify that you
control the license before acting.
