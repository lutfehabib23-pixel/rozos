# init runs "service:" as root (it checks and downloads); the desktop runs "run:" (it asks) - help rozupdate
name: rozOS updates (checks for a new rozOS in the background)
service: rozupdate --service
run: rozupdate --daemon
