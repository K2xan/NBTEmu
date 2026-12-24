# Runs on the head unit (started over SSH by the live window and by navsim.py): writes directions the way nbt-aacp's phone
# session does. It collects lines; a line with a dot puts them in place in one go (as aacp does). aacp's phone service
# (native_service) reports "no phone" several times a second, which hides the directions: it is paused meanwhile and
# resumed at the end, also when the connection breaks (then the input ends too).
cd /fs/ram3/nbt-aa-native || { echo "aacp is not running on the head unit" >&2; exit 3; }
trap '' HUP PIPE
slay -f -s SIGSTOP native_service >/dev/null 2>&1
: > nav.sim
while read -r l; do
  if [ "$l" = . ]; then
    mv -f nav.sim nav.state; : > nav.sim
    echo "state=running" > /fs/ram3/nbt-aa-state
  else echo "$l" >> nav.sim; fi
done
rm -f nav.sim nav.state
slay -f -s SIGCONT native_service >/dev/null 2>&1
