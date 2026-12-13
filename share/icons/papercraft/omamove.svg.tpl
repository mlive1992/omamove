<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">
  <title>Omamove</title>
  <desc>An open moving box seen from the front, in the theme's colors: two lilac flaps folded open, a pale desktop window peeking out, and a blue front with a shipping label and a hand-hold, each piece with a hard shadow, on a transparent background.</desc>
  <defs>
    <linearGradient id="front" x1="0" y1="0" x2="1" y2="1">
      <stop stop-color="{{ icon_main }}"/>
      <stop offset="1" stop-color="{{ icon_main_end }}"/>
    </linearGradient>
  </defs>
  <g transform="translate(256 256) scale(1.2) translate(-256 -262)">
    <!-- The two flaps, folded open; one hard shadow each. -->
    <path d="M100 212L252 212L214 150L70 166Z" fill="{{ icon_shadow }}" stroke="{{ icon_shadow }}" stroke-width="12" stroke-linejoin="round" transform="translate(0 8)"/>
    <path d="M100 212L252 212L214 150L70 166Z" fill="{{ icon_mark }}" stroke="{{ icon_mark }}" stroke-width="12" stroke-linejoin="round"/>
    <path d="M260 212L412 212L442 166L298 150Z" fill="{{ icon_shadow }}" stroke="{{ icon_shadow }}" stroke-width="12" stroke-linejoin="round" transform="translate(0 8)"/>
    <path d="M260 212L412 212L442 166L298 150Z" fill="{{ icon_mark }}" stroke="{{ icon_mark }}" stroke-width="12" stroke-linejoin="round"/>
    <!-- Your desktop, packed and peeking out. -->
    <rect x="160" y="108" width="192" height="150" rx="14" fill="{{ icon_shadow }}" transform="translate(0 6)"/>
    <rect x="160" y="108" width="192" height="150" rx="14" fill="{{ icon_paper }}"/>
    <rect x="186" y="132" width="88" height="14" rx="7" fill="{{ icon_ink }}"/>
    <rect x="186" y="160" width="128" height="14" rx="7" fill="{{ icon_ink }}" opacity=".55"/>
    <!-- The front of the box. -->
    <rect x="96" y="212" width="320" height="208" rx="20" fill="{{ icon_shadow }}" transform="translate(0 8)"/>
    <rect x="96" y="212" width="320" height="208" rx="20" fill="url(#front)"/>
    <!-- Shipping label and the hand-hold cut into the side. -->
    <rect x="132" y="252" width="124" height="70" rx="10" fill="{{ icon_paper }}"/>
    <rect x="150" y="272" width="72" height="11" rx="5.5" fill="{{ icon_ink }}"/>
    <rect x="150" y="294" width="50" height="11" rx="5.5" fill="{{ icon_ink }}" opacity=".55"/>
    <rect x="312" y="262" width="72" height="20" rx="10" fill="{{ icon_shadow }}" opacity=".4"/>
    <rect x="124" y="376" width="96" height="14" rx="7" fill="{{ icon_shadow }}" opacity=".35"/>
  </g>
</svg>
