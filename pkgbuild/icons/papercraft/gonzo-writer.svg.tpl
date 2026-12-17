<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">
  <title>Gonzo</title>
  <desc>A stylized Raoul Duke head seen from the front: a pale bucket hat with an accent band, oversized aviator sunglasses in the theme's main color, and a cigarette in a dark holder with a glowing tip, each piece with a hard shadow.</desc>
  <defs>
    <linearGradient id="main" x1="0" y1="0" x2="1" y2="1">
      <stop stop-color="{{ icon_main }}"/>
      <stop offset="1" stop-color="{{ icon_main_end }}"/>
    </linearGradient>
    <linearGradient id="ember" x1="0" y1="0" x2="1" y2="1">
      <stop stop-color="{{ icon_orange }}"/>
      <stop offset="1" stop-color="{{ icon_red }}"/>
    </linearGradient>
  </defs>
  <g transform="translate(256 256) scale(1.16) translate(-256 -254)">
    <!-- Stylized curling smoke wisp rising from the ember. -->
    <path d="M416 286C432 264 406 244 422 222C432 208 424 192 412 184" fill="none" stroke="{{ icon_ink }}" stroke-width="11" stroke-linecap="round" opacity=".75"/>

    <!-- Ears peeking below the hat brim. -->
    <ellipse cx="136" cy="280" rx="15" ry="24" fill="{{ icon_shadow }}" transform="translate(0 7)"/>
    <ellipse cx="136" cy="280" rx="15" ry="24" fill="{{ icon_paper }}" stroke="{{ icon_edge }}" stroke-width="4"/>
    <ellipse cx="332" cy="280" rx="15" ry="24" fill="{{ icon_shadow }}" transform="translate(0 7)"/>
    <ellipse cx="332" cy="280" rx="15" ry="24" fill="{{ icon_paper }}" stroke="{{ icon_edge }}" stroke-width="4"/>

    <!-- Angular stylized head & jaw silhouette; one hard shadow. -->
    <path d="M140 220H328V296C328 330 314 360 290 384L264 408C252 418 216 418 204 408L178 384C154 360 140 330 140 296Z" fill="{{ icon_shadow }}" transform="translate(0 10)"/>
    <path d="M140 220H328V296C328 330 314 360 290 384L264 408C252 418 216 418 204 408L178 384C154 360 140 330 140 296Z" fill="{{ icon_paper }}" stroke="{{ icon_edge }}" stroke-width="4" stroke-linejoin="round"/>

    <!-- Classic droopy Raoul Duke bucket hat: brim underside, crown, bold band, sloping brim. -->
    <g transform="rotate(-4 234 176)">
      <!-- Hard drop shadow -->
      <path d="M84 226C94 176 120 156 136 150L148 96C153 76 172 66 234 66C296 66 315 76 320 96L332 150C348 156 374 176 384 226C387 240 374 248 356 242C306 226 162 226 112 242C94 248 81 240 84 226Z" fill="{{ icon_shadow }}" transform="translate(0 10)"/>
      <!-- Dark brim underside arching over the brow -->
      <path d="M92 228C144 206 324 206 376 228C380 238 370 246 354 242C302 228 166 228 114 242C98 246 88 238 92 228Z" fill="{{ icon_ink }}"/>
      <!-- Softly domed bucket crown -->
      <path d="M135 158L148 96C153 76 172 66 234 66C296 66 315 76 320 96L333 158Z" fill="{{ icon_paper }}" stroke="{{ icon_edge }}" stroke-width="4" stroke-linejoin="round"/>
      <!-- Bold hatband in theme mark color -->
      <path d="M139 132H329L335 158H133Z" fill="{{ icon_mark }}"/>
      <!-- Downward-sloping bucket brim -->
      <path d="M84 226C94 176 120 156 138 156H330C348 156 374 176 384 226C386 234 378 238 364 233C312 215 156 215 104 233C90 238 82 234 84 226Z" fill="{{ icon_paper }}" stroke="{{ icon_edge }}" stroke-width="4" stroke-linejoin="round"/>
      <!-- Subtle stitched brim crease -->
      <path d="M136 166Q234 156 332 166" fill="none" stroke="{{ icon_shadow }}" stroke-width="4" stroke-linecap="round" opacity=".2"/>
    </g>

    <!-- Oversized teardrop aviator sunglasses with classic double bridge. -->
    <g>
      <!-- Drop shadow -->
      <g fill="{{ icon_shadow }}" transform="translate(0 7)">
        <path d="M118 248Q118 232 140 232H208Q224 232 224 250C224 286 206 324 170 326C134 328 118 296 118 264Z"/>
        <path d="M244 250Q244 232 260 232H328Q350 232 350 248V264C350 296 334 328 298 326C262 324 244 286 244 250Z"/>
      </g>
      <!-- Double bridge (top brow bar + lower nose bridge) -->
      <rect x="196" y="232" width="76" height="9" rx="4.5" fill="{{ icon_contrast }}"/>
      <rect x="212" y="253" width="44" height="7" rx="3.5" fill="{{ icon_contrast }}"/>
      <!-- Left teardrop lens -->
      <path d="M118 248Q118 232 140 232H208Q224 232 224 250C224 286 206 324 170 326C134 328 118 296 118 264Z" fill="url(#main)" stroke="{{ icon_contrast }}" stroke-width="9" stroke-linejoin="round"/>
      <!-- Right teardrop lens -->
      <path d="M244 250Q244 232 260 232H328Q350 232 350 248V264C350 296 334 328 298 326C262 324 244 286 244 250Z" fill="url(#main)" stroke="{{ icon_contrast }}" stroke-width="9" stroke-linejoin="round"/>
      <!-- Twin diagonal glass reflections -->
      <path d="M142 248L164 248L144 296L134 288Z" fill="{{ icon_paper }}" opacity=".48"/>
      <path d="M174 248L184 248L166 288L158 284Z" fill="{{ icon_paper }}" opacity=".28"/>
      <path d="M268 248L290 248L270 296L260 288Z" fill="{{ icon_paper }}" opacity=".48"/>
      <path d="M300 248L310 248L292 288L284 284Z" fill="{{ icon_paper }}" opacity=".28"/>
    </g>

    <!-- Clenched Gonzo grin -->
    <path d="M206 360Q234 366 262 355" fill="none" stroke="{{ icon_contrast }}" stroke-width="8" stroke-linecap="round"/>

    <!-- Sleek cigarette holder (mouthpiece) + cigarette + glowing ember. -->
    <g transform="translate(256 356) rotate(-18)">
      <!-- Hard shadow -->
      <path d="M0 -6L96 -10L164 -10Q172 -10 172 0Q172 10 164 10L96 10L0 6Z" fill="{{ icon_shadow }}" transform="translate(0 7)"/>
      <!-- Tapered dark mouthpiece/holder -->
      <path d="M-2 -5L96 -11V11L-2 5Z" fill="{{ icon_contrast }}"/>
      <!-- Accent collar band on holder -->
      <rect x="82" y="-11" width="14" height="22" rx="2" fill="{{ icon_mark }}"/>
      <!-- Cigarette stick -->
      <rect x="96" y="-10" width="54" height="20" rx="2" fill="{{ icon_paper }}" stroke="{{ icon_contrast }}" stroke-width="4"/>
      <!-- Glowing ember tip -->
      <path d="M148 -10H164Q172 -10 172 0Q172 10 164 10H148Z" fill="url(#ember)"/>
    </g>
  </g>
</svg>
