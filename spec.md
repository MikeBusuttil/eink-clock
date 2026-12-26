I have an eInk device connected via USB with the switch toggled to battery.  Not sure what the make/model is off hand but I can look it up if needed.  I have this computers web cam looking at it for you to see what you're doing.  I want this thing to be nothing more than a big digital clock.  saying only 8:57 pm (or whatever the time is) in white while the rest of the screen is black.  Take your time and get er done

WiFi credentials can be found in ~/.config/wifi

Beautiful, here are 2 minor spec changes
- every night/morning from 10pm to 8am I want a white progress bar to gradually fill up both the top & bottom margins.  The progress should be linear and go from left to right.  You only need to update every time the minute changes if that makes things simpler.  Leave a small gutter between the time and the progress bars
- the ":" should remain fixed in place as well as the "m" in am & pm.  The reason for this is to make as little noticeable change as possible between display states

Make a ## Quick Start section that has 3 instructions/steps
1. connect
2. run whatever (& a ```sh block with a 1-liner (preferably))
3. desolder LED (and show charge_led.png)
