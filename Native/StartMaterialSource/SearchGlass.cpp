#include <windows.h>
#undef GetCurrentTime
#include "SearchGlass.h"
#include "GlintProfile.h"
#include "StartGlint.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <string>
#include <utility>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <cwchar>

namespace search_glass {

namespace {

// Share the XAML glint profile with the WebView canvas, including focus feedback.
std::wstring const& GlintStyle()
{
    static const auto style = [] {
        using namespace glass_optics::glint;
        auto rgb = [](auto c) {
            return std::to_wstring(c.R)+L","+std::to_wstring(c.G)+L","+std::to_wstring(c.B);
        };
        auto result = L"{inset:"+std::to_wstring(inset)+L",stroke:"+std::to_wstring(stroke)+
            L",reach:"+std::to_wstring(reach+spread)+L",hover:"+std::to_wstring(hoverAlpha)+
            L",focus:"+std::to_wstring(focusAlpha)+L",light:'"+rgb(light)+L"',dark:'"+rgb(dark)+L"',stops:[";
        for (auto const& stop : stops)
            result += L"["+std::to_wstring(stop.at)+L",'rgba("+rgb(stop.color)+L","+
                std::to_wstring(stop.color.A/255.f)+L")'],";
        return result + L"]}";
    }();
    return style;
}

// The Windows Search home page is a local package document. Its groups and commands remain native to Search.
constexpr wchar_t stylePage[] = LR"JS((function (dark, red, green, blue, density, menuTint, transmission, menuTone, glint, menuBlur) {
    var key = '__desktopGlassSearch';
    var home = '#root.zeroInput19H1:not(.fileExplorer)';
    var commands = '.contextMenu:not(.advancedScopesDropdown):not(.moreScopesDropdown)';
    var container = document.getElementById('menuContainer');
    var old = window[key];
    // A Search page may build or replace the menu after DOMContentLoaded.
    // Rebind on the existing theme refresh or before the next native menu.
    if (old && (!document.head || old.palette.parentNode!==document.head || old.container!==container)) {
        old.dispose(); old = null;
    }
    if (old) {
        var css = theme();
        if (old.palette.textContent !== css) old.palette.textContent = css;
        old.refresh(); return 'ready';
    }
    function theme() {
        var ink = dark ? '#fafbfd' : '#121822';
        var color = red + ',' + green + ',' + blue;
        var panel = 'rgba(' + color + ',' + density + ')';
        // Search home owns these lists inside the WebView. Leave dropdowns,
        // native layout, keyboard navigation and command handlers alone.
        var m = home+' #menuContainer.dgAppCommands > '+commands;
        var rgb = menuTint || (dark ? 0x182536 : 0xe1edf7);
        var r = (rgb >> 16)&255, g = (rgb >> 8)&255, b = rgb&255;
        // Search already blurs the whole pane. Drop only the command list's
        // additional 60px filter; the pane remains the sole source of glass.
        // Filter only the backdrop behind the rim canvas. Its own lens pixels,
        // the command text and the hover outline stay sharp.
        var filter = menuBlur ? 'blur('+menuBlur+'px)' : 'none';
        var alpha = (100-transmission)/100;
        var tintLuma = (r*299+g*587+b*114)/1000;
        var backdropLuma = dark ? 24 : 232;
        var light = menuTone ? menuTone === 1 : alpha*tintLuma+(1-alpha)*backdropLuma < 140;
        var menuInk = light ? '#fafdff' : '#121a25';
        function glyphs(scope,light,ink) {
            if (window.matchMedia('(forced-colors: active)').matches) return '';
            var icon=scope+' .iconContainer';
            var filter='brightness(0) invert('+(light?'98%':'8%')+')';
            return icon+','+icon+' .icon,'+icon+' .iconContent,'+icon+' .iconContent::before'+
                '{color:'+ink+'!important;-webkit-text-fill-color:'+ink+'!important}'+
                icon+' img[data-dg-ink]{-webkit-filter:'+filter+'!important;filter:'+filter+'!important}';
        }
        var menu = glyphs(home+' #qfContainer .suggestion',dark,ink)+
            glyphs(home+' #menuContainer.dgAppCommands .menuItem',light,menuInk)+
            home+' #menuContainer.dgAppCommands{background:transparent!important;box-shadow:none!important}'+
            m+'::before{content:none!important;backdrop-filter:none!important;-webkit-backdrop-filter:none!important}'+
            home+' #menuContainer.dgAppCommands > canvas.dgRim{background:rgba('+r+','+g+','+b+','+alpha+')!important;'+
            'backdrop-filter:'+filter+'!important;-webkit-backdrop-filter:'+filter+'!important}'+
            m+'{background:transparent!important;'+
            'color:'+menuInk+'!important;border-color:transparent!important;box-shadow:none!important}'+
            m+' .menuItem,'+m+' .menuItem *{color:'+menuInk+'!important}'+
            '@media not all and (forced-colors:active){'+
            m+' .menuItem:hover,'+m+' .menuItem:focus,'+m+' .menuItem.sa_hv,'+m+' .menuItem[aria-selected=true]'+
            '{outline-color:transparent!important;background:transparent!important;border-color:transparent!important;box-shadow:none!important}}';
        return menu+
            '#root,#root .groupTitle,#root .groupHeader,#root .suggestion,#root .suggestion .suggDetailsContainer,' +
            '#root .suggestion .suggText,#root .suggestion .suggTitle,#optionsButton,' +
            '#localPane .previewDataSection,#localPane .details,#localPane button{color:' + ink + '!important}' +
            '#qfContainer ul.suggsList,#qfContainer li.suggestion.selectable,#qfContainer #optionsButton,#localPane.previewContainer{' +
            'background:' + panel + '!important;border-color:rgba(164,191,217,.20)!important;' +
            'box-shadow:none!important}' +
            // Search Home reserves a transparent border for input feedback. Keep its layout and hit area.
            '#root.zeroInput19H1 #qfContainer ul.suggsList,' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:not(:focus):not(.sa_hv):not([aria-selected=true]),' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:hover{' +
            'background:transparent!important;border-color:transparent!important}' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:hover:focus-visible{' +
            'outline-color:transparent!important}' +
            '#qfContainer li.suggestion.selectable .suggDetailsContainer,#qfContainer li.suggestion.selectable .suggContainer{' +
            'background:transparent!important;box-shadow:none!important}' +
            '#root .scope-tile:not([aria-selected=true]) .scope-tile__title{' +
            'background:' + panel + '!important;color:' + ink + '!important}' +
            '#qfContainer li.suggestion.selectable:focus-visible,#qfContainer #optionsButton:focus-visible{' +
            'outline:1px solid rgba(141,183,234,.84)!important;outline-offset:-2px}';
    }
    if (!document.head || !document.body) return 'pending';
    var palette = document.createElement('style');
    palette.textContent = theme();
    document.head.appendChild(palette);
    // Packaged search also uses rasterized monochrome glyphs. A CSS text
    // color alone cannot recolor them. Keep colored art and solid tiles intact.
    var icons=home+' #qfContainer .suggestion .iconContainer img,'+
        home+' #menuContainer.dgAppCommands .menuItem .iconContainer img';
    function lineArt(img) {
        if (!img.complete || !img.naturalWidth || !img.naturalHeight) return false;
        try {
            var s=document.createElement('canvas');
            s.width=Math.min(64,img.naturalWidth);s.height=Math.min(64,img.naturalHeight);
            var ctx=s.getContext('2d');
            ctx.drawImage(img,0,0,s.width,s.height);
            var rgba=ctx.getImageData(0,0,s.width,s.height).data, area=0, ink=0;
            for (var i=0;i<rgba.length;i+=4) {
                var a=rgba[i+3];
                if (a<16) continue;
                var lo=Math.min(rgba[i],rgba[i+1],rgba[i+2]), hi=Math.max(rgba[i],rgba[i+1],rgba[i+2]);
                if (hi-lo>12) return false;
                if (a<64 && (hi>60 && lo<195)) continue;
                if (hi>80 && lo<175) return false;
                var sign=hi<128?-1:1;
                if (ink && ink!==sign) return false;
                ink=sign;area+=a/255;
            }
            return area>0 && area<s.width*s.height*.42;
        } catch (_) { return false; }
    }
    var seenIcons=new WeakMap();
    function markIcon(img) {
        if (!img.matches(icons)) return;
        var src=img.currentSrc || img.src;
        if (src && seenIcons.get(img)===src) return;
        img.removeAttribute('data-dg-ink');
        if (!img.complete || !img.naturalWidth) return;
        seenIcons.set(img,src);
        if (lineArt(img)) img.setAttribute('data-dg-ink','');
    }
    function loaded(event) { if (event.target.tagName==='IMG') markIcon(event.target); }
    function scanIcons(root) {
        var nodes=root.querySelectorAll(icons);
        for (var i=0;i<nodes.length;i++) markIcon(nodes[i]);
    }
)JS"
LR"JS(    // The local page can attach a predecoded image (no document load
    // event) or recycle a detached command row with a different icon.
    var iconWatch=new MutationObserver(function(records){
        for (var i=0;i<records.length;i++) {
            var change=records[i];
            if (change.type==='attributes') {
                var image=change.target;
                if (image.tagName==='IMG') {
                    seenIcons.delete(image);
                    image.removeAttribute('data-dg-ink');
                    markIcon(image);
                }
                continue;
            }
            for (var j=0;j<change.addedNodes.length;j++) {
                var node=change.addedNodes[j];
                if (node.nodeType!==1) continue;
                if (node.tagName==='IMG') markIcon(node);
                else if (node.childElementCount) scanIcons(node);
            }
        }
    });
    iconWatch.observe(document.body,{childList:true,subtree:true,attributes:true,attributeFilter:['src','srcset']});
    document.addEventListener('load',loaded,true);
    scanIcons(document);
    // The local Search template paints an opaque parent below the list.
    // It reuses that parent for scope dropdowns. Follow only its direct
    // command list and remove the marker on replacement or teardown.
)JS"
LR"JS(    var menuWatch=null, list=null, rim=null, rect=null, geometry='', ticket=Date.now()%99000000;
    var keyboard=false, disposed=false;
    function notify() {
        // Only a wakeup. Geometry is read on the next package-checked eval.
        try { window.external.notify('DesktopGlass.MenuChanged'); } catch (_) {}
    }
    function clearMenu() {
        if (rim) rim.remove();
        list=null; rim=null; rect=null; geometry=''; keyboard=false;
    }
    function syncMenu() {
        if (disposed || !container) return;
        var item=container.firstElementChild;
        var open=item && item.matches(commands) && container.classList.contains('show') && document.querySelector(home);
        if (container.classList.contains('dgAppCommands')!==!!open)
            container.classList.toggle('dgAppCommands',!!open);
        if (!open) {
            if (list) { releaseHover(); clearMenu(); notify(); queue(); }
            return;
        }
        if (item!==list || !rim || rim.parentNode!==container) {
            clearMenu(); list=item;
            scanIcons(list);
            rim=document.createElement('canvas');
            rim.className='dgRim'; rim.setAttribute('aria-hidden','true');
            rim.style.cssText='position:absolute;pointer-events:none;z-index:-1;background:transparent';
            // menuContainer is a positioned stacking context. Its original
            // first child stays in place and owns all native menu commands.
            container.appendChild(rim);
        }
        var box=list.getBoundingClientRect(), parent=container.getBoundingClientRect();
        var d=window.devicePixelRatio || 1;
        var x=Math.round(box.left*d), y=Math.round(box.top*d);
        var w=Math.round(box.right*d)-x, h=Math.round(box.bottom*d)-y;
        var radius=parseFloat(getComputedStyle(list).borderTopLeftRadius)||0;
        var next=[x,y,w,h,Math.round(radius*d)].join(',');
        if (geometry!==next) {
            releaseHover();
            ticket=ticket%99999998+1;
            geometry=next; rect=box;
            rim.width=1; rim.height=1;
            rim.style.left=(box.left-parent.left-container.clientLeft)+'px';
            rim.style.top=(box.top-parent.top-container.clientTop)+'px';
            rim.style.width=box.width+'px'; rim.style.height=box.height+'px';
            rim.style.borderRadius=radius+'px';
            notify();
        }
        if (!nativeHover) queue();
    }
    function putRim(id,w,h,data) {
        if (!rim || id!==ticket || !geometry || !container.contains(list)) return;
        var dims=geometry.split(',');
        if (w!==+dims[2] || h!==+dims[3] || w<=0 || h<=0) return;
        var bytes=atob(data), ctx=rim.getContext('2d'), img=ctx.createImageData(w,h);
        for (var i=0;i<bytes.length;) {
            if (i+6>bytes.length) return;
            var p=bytes.charCodeAt(i)+256*bytes.charCodeAt(i+1)+65536*bytes.charCodeAt(i+2)+16777216*bytes.charCodeAt(i+3);
            var n=bytes.charCodeAt(i+4)+256*bytes.charCodeAt(i+5); i+=6;
            if (!n || p+n>w*h || i+4*n>bytes.length) return;
            for (var j=4*p,end=j+4*n;j<end;j++) img.data[j]=bytes.charCodeAt(i++);
        }
        if (rim.width!==w || rim.height!==h) { rim.width=w; rim.height=h; }
        ctx.putImageData(img,0,0);
    }
)JS"
LR"JS(    var canvas = document.createElement('canvas');
    canvas.setAttribute('aria-hidden','true');
    canvas.style.cssText = 'position:fixed;left:0;top:0;width:100%;height:100%;pointer-events:none;z-index:1000000';
    document.body.appendChild(canvas);
    var pointer = null, queued = false, limit=0, due=0, localInput=-Infinity;
    function queue() { if (!queued && !disposed) { queued=true; requestAnimationFrame(draw); } }
    function observeMenu() {
        if (!container) return;
        menuWatch=new MutationObserver(function (records) {
            for (var i=0;i<records.length;i++) {
                if (records[i].target!==rim) { syncMenu(); return; }
            }
        });
        menuWatch.observe(container,{childList:true,subtree:true,attributes:true,
            attributeFilter:['class','style','aria-selected','aria-activedescendant']});
        syncMenu();
    }
    observeMenu();
    window.addEventListener('resize',resync);
    document.addEventListener('scroll',resync,true);
    // A palette refresh revalidates geometry. It does not invalidate the
    // native hover lease on an unchanged row.
    function refreshGeometry() {
        if (list || (container && container.classList.contains('show'))) syncMenu();
    }
    function resync() { releaseHover(); refreshGeometry(); }
    var nativeHover=false, nativeItem=null;
    function pointerTarget(x,y) {
        if (keyboard || x<0 || y<0 || x>=innerWidth || y>=innerHeight ||
            window.matchMedia('(forced-colors:active)').matches) return null;
        var el=document.elementFromPoint(x,y);
        if (!el) return null;
        if (list) {
            var row=el.closest('.menuItem');
            return row && list.contains(row) ? row : null;
        }
        return document.querySelector('#root.zeroInput19H1') &&
            el.closest('#qfContainer li.suggestion.selectable,#qfContainer #optionsButton');
    }
    function releaseHover() {
        if (nativeHover) { nativeHover=false; nativeItem=null; notify(); }
    }
    function move(e) {
        localInput=performance.now();
        if (!keyboard && pointer && pointer[0]===e.clientX && pointer[1]===e.clientY) return;
        keyboard=false; pointer=[e.clientX,e.clientY];
        if (nativeHover && pointerTarget(e.clientX,e.clientY)===nativeItem) return;
        releaseHover(); queue();
    }
    function exit() { releaseHover(); localInput=performance.now(); if (pointer) { pointer=null; queue(); } }
    function keydown() { releaseHover(); if (list) { keyboard=true; queue(); } }
    function focus() { if (list) queue(); }
    function outline(g,x,y,w,h,r) {
        g.beginPath(); g.moveTo(x+r,y); g.lineTo(x+w-r,y); g.quadraticCurveTo(x+w,y,x+w,y+r);
        g.lineTo(x+w,y+h-r); g.quadraticCurveTo(x+w,y+h,x+w-r,y+h);
        g.lineTo(x+r,y+h); g.quadraticCurveTo(x,y+h,x,y+h-r);
        g.lineTo(x,y+r); g.quadraticCurveTo(x,y,x+r,y); g.closePath();
    }
    function drawMenu(g) {
        if (!rect || !container.contains(list) || window.matchMedia('(forced-colors:active)').matches) return;
        var hit=!keyboard && pointer && document.elementFromPoint(pointer[0],pointer[1]);
        var item=hit && hit.closest('.menuItem');
        var hover=!!item && list.contains(item);
        if (!hover) {
            var active=document.activeElement;
            var id=active && active.getAttribute('aria-activedescendant');
            if (id) active=document.getElementById(id);
            item=active && active.closest('.menuItem');
            if (!item || !list.contains(item)) item=list.querySelector('.menuItem.sa_hv,.menuItem[aria-selected=true]');
        }
        if (!item) return;
        var b=item.getBoundingClientRect(), inset=glint.inset;
        var x=b.left+inset,y=b.top+inset,w=b.width-2*inset,h=b.height-2*inset;
        if (w<8 || h<8) return;
        var px=hover?pointer[0]:x+w*.28, py=hover?pointer[1]:y;
        var rgb=getComputedStyle(item).color.match(/[0-9]+/g);
        var light=rgb && (+rgb[0]+ +rgb[1]+ +rgb[2])<384;
        g.save();
        outline(g,rect.left,rect.top,rect.width,rect.height,parseFloat(getComputedStyle(list).borderTopLeftRadius)||0);
        g.clip();
        outline(g,x,y,w,h,Math.min(parseFloat(getComputedStyle(item).borderTopLeftRadius)||4,w/2,h/2));
        g.lineWidth=1;
        g.strokeStyle='rgba('+(light?glint.light:glint.dark)+','+(hover?glint.hover:glint.focus)/255+')';
        g.stroke();
        var beam=g.createRadialGradient(px,py,0,px,py,glint.reach);
        glint.stops.forEach(function (stop) { beam.addColorStop(stop[0],stop[1]); });
        g.lineWidth=glint.stroke; g.strokeStyle=beam; g.stroke(); g.restore();
    }
)JS"
LR"JS(    function draw(stamp) {
        // WebView can expose integer milliseconds. Keep the phase across
        // adjacent frames instead of discarding an early 16 ms callback.
        if (!disposed && limit>1 && stamp+1<due) { requestAnimationFrame(draw); return; }
        if (limit>1) {
            var period=1000/limit;
            due=(!due || stamp-due>=period ? stamp : due)+period;
        }
        queued=false;
        if (disposed || nativeHover) return;
        var scale = Math.min(2,window.devicePixelRatio || 1);
        // Keep native command hit testing and the background independent.
        // The home page draws only one item. Do not clear a full WebView
        // bitmap on every sweep or read layout after changing canvas size.
        var targets = '#qfContainer li.suggestion.selectable,#qfContainer #optionsButton';
        var region=list && rect, selectedItem=null, selectedBox=null;
        if (!list && document.querySelector('#root.zeroInput19H1')) {
            var hit=pointer && document.elementFromPoint(pointer[0],pointer[1]);
            selectedItem=hit && hit.closest(targets);
            if (!selectedItem) { canvas.style.visibility='hidden'; return; }
            selectedBox=selectedItem.getBoundingClientRect();
            region=selectedBox;
        }
        if (canvas.style.visibility==='hidden') canvas.style.visibility='visible';
        var left=region?Math.floor(region.left*scale):0, top=region?Math.floor(region.top*scale):0;
        var width=region?Math.ceil(region.right*scale)-left:Math.round(innerWidth*scale);
        var height=region?Math.ceil(region.bottom*scale)-top:Math.round(innerHeight*scale);
        if (width<=0 || height<=0) return;
        if (canvas.width!==width || canvas.height!==height || canvas._x!==left || canvas._y!==top || canvas._scale!==scale) {
            canvas.style.left=(left/scale)+'px'; canvas.style.top=(top/scale)+'px';
            canvas.style.width=(width/scale)+'px'; canvas.style.height=(height/scale)+'px';
            canvas._x=left; canvas._y=top; canvas._scale=scale;
        }
        if (canvas.width !== width || canvas.height !== height) { canvas.width = width; canvas.height = height; }
        var g = canvas.getContext('2d');
        g.setTransform(scale,0,0,scale,-left,-top);
        g.clearRect(left/scale,top/scale,width/scale,height/scale);
        if (list) { drawMenu(g); return; }
        if (!pointer) return;
        var px = pointer[0], py = pointer[1];
        var items=selectedItem ? [selectedItem] : document.querySelectorAll(targets);
        for (var i=0;i<items.length;i++) {
            var item=items[i], box=selectedBox || item.getBoundingClientRect();
            var x=box.left+1, y=box.top+1, w=box.width-2, h=box.height-2;
            if (w<8 || h<8 || y+h<0 || y>innerHeight || x+w<0 || x>innerWidth) continue;
            var dx=Math.max(x-px,px-x-w,0), dy=Math.max(y-py,py-y-h,0);
            var reach=1-Math.sqrt(dx*dx+dy*dy)/36;
            if (reach<=0) continue;
            var nativeRadius=parseFloat(getComputedStyle(item).borderTopLeftRadius);
            var r=Math.min(nativeRadius||6,w/2,h/2);
            outline(g,x,y,w,h,r);
            if (dx===0 && dy===0) { g.lineWidth=1; g.strokeStyle='rgba(218,237,253,.60)'; g.stroke(); }
            var light=g.createRadialGradient(px,py,0,px,py,30+42*reach);
            light.addColorStop(0,'rgba(255,252,242,'+(.92*reach)+')');
            light.addColorStop(.53,'rgba(188,225,253,'+(.5*reach)+')'); light.addColorStop(1,'rgba(188,225,253,0)');
            g.lineWidth=1.5; g.strokeStyle=light; g.stroke();
        }
    }
    document.addEventListener('pointermove',move,true);
    document.addEventListener('mousemove',move,true);
    document.documentElement.addEventListener('pointerleave',exit);
    window.addEventListener('blur',exit);
    document.addEventListener('scroll',queue,true);
)JS"
LR"JS(    function rebindMenu() {
        var current = document.getElementById('menuContainer');
        if (current===container) return;
        if (menuWatch) menuWatch.disconnect();
        if (container) container.classList.remove('dgAppCommands');
        clearMenu(); notify();
        container = current;
        window[key].container = current;
        observeMenu();
    }
    document.addEventListener('contextmenu',rebindMenu,true);
    document.addEventListener('keydown',keydown,true);
    document.addEventListener('focusin',focus,true);
    document.addEventListener('focusout',focus,true);
    window[key] = {palette:palette, container:container, rim:putRim, refresh:refreshGeometry, point:function (x,y,hz,hosted) {
        if (limit!==hz) { limit=hz||0; due=0; }
        var outside=x<0 || y<0 || x>=innerWidth || y>=innerHeight;
        // Local DOM events are newer than queued native pointer messages.
        if (!keyboard && performance.now()-localInput>90 && (outside ? !!pointer : !pointer || x!==pointer[0] || y!==pointer[1])) {
            pointer=outside ? null : [x,y]; queue();
        }
        var result=geometry ? 'menu,'+ticket+','+geometry : 'ready';
        if (!hz) return result;
        var row=pointerTarget(x,y);
        if (row && !outside) {
            var b=row.getBoundingClientRect(), s=getComputedStyle(row), ink=s.color.match(/[0-9]+/g);
            if (b.width>=10 && b.height>=10 && b.left>=0 && b.top>=0 &&
                b.right<=innerWidth+1 && b.bottom<=innerHeight+1) {
                var light=ink && (+ink[0]+ +ink[1]+ +ink[2])<384;
                result+='|'+[b.left,b.top,b.right,b.bottom,parseFloat(s.borderTopLeftRadius)||0,light?1:0].map(Math.round).join(',');
                if (hosted) {
                    nativeHover=true; nativeItem=row;
                    canvas.style.visibility='hidden'; return result;
                }
            }
        }
        if (nativeHover) { releaseHover(); queue(); }
        return result;
    }, dispose:function () {
        disposed=true;
        iconWatch.disconnect();
        document.removeEventListener('load',loaded,true);
        var marked=document.querySelectorAll('img[data-dg-ink]');
        for (var j=0;j<marked.length;j++) marked[j].removeAttribute('data-dg-ink');
        document.removeEventListener('keydown',keydown,true);
        document.removeEventListener('focusin',focus,true);
        document.removeEventListener('focusout',focus,true);
        document.removeEventListener('pointermove',move,true);
        document.removeEventListener('mousemove',move,true);
        document.documentElement.removeEventListener('pointerleave',exit);
        window.removeEventListener('blur',exit);
        document.removeEventListener('scroll',queue,true);
        document.removeEventListener('contextmenu',rebindMenu,true);
        window.removeEventListener('resize',resync);
        document.removeEventListener('scroll',resync,true);
        if (menuWatch) menuWatch.disconnect();
        if (container) container.classList.remove('dgAppCommands');
        clearMenu(); canvas.remove(); palette.remove(); delete window[key];
    }};
    return 'ready';
})JS";

}

// Geometry is a hint from the same checked response as the rim bounds.
// Never put a new visual into the WebView slot owned by the optical plane.
bool Surface::MovePointer(int x, int y) noexcept
{
    if (!lastHosted || !arranged || *changed || !PtInRect(&hit,POINT{x,y})) return false;
    try {
        if (x!=painted.x || y!=painted.y) {
            hover.reflection.EllipseCenter({offset.X+x,offset.Y+y});
            painted={x,y};
        }
        return true;
    } catch (...) {ClearPointer();return false;}
}

void Surface::ReadTarget(std::wstring_view tail, bool menu) noexcept
{
    arranged=false;
    int l{},t{},r{},b{},corner{},ink{};
    if (tail.empty() || tail.size()>48 || tail.find_first_not_of(L"0123456789,")!=tail.npos ||
        swscanf_s(tail.data(),L"%5d,%5d,%5d,%5d,%5d,%1d",&l,&t,&r,&b,&corner,&ink)!=6 ||
        r-l<10 || b-t<10 || r>16384 || b>16384 || corner>1024 || ink>1) {
        hit={}; hover.Hide(); return;
    }
    if (homeStyle==menu) hover.Detach();
    homeStyle=!menu;
    hit={l,t,r,b};
    radius=corner; light=ink!=0;
}

bool Surface::ShowPointer(winrt::Windows::UI::Xaml::Controls::WebView const& web, int x, int y) noexcept
{
    namespace xm=winrt::Windows::UI::Xaml;
    namespace gp=glass_optics::glint;
    try {
        if (!PtInRect(&hit,POINT{x,y}) || hit.right>web.ActualWidth()+1 || hit.bottom>web.ActualHeight()+1) {
            arranged=false; hover.Hide(); return false;
        }
        if (MovePointer(x,y)) return true;
        auto host=xm::Media::VisualTreeHelper::GetParent(web).try_as<xm::FrameworkElement>();
        if (!host || !host.IsLoaded()) {hover.Hide();return false;}
        if (hover.element.get()!=host) {
            hover.Detach();
            hover.element=winrt::make_weak(host);
        }
        if (!hover.EnsureVisual(host,homeStyle)) return false;
        const auto origin=web.TransformToVisual(host).TransformPoint({0,0});
        const float inset=homeStyle?1.f:gp::inset;
        const float width=hit.right-hit.left-2*inset, height=hit.bottom-hit.top-2*inset;
        const float roundness=std::min(float(radius?radius:(homeStyle?6:4)),std::min(width,height)*.5f);
        hover.visual.Size({float(host.ActualWidth()),float(host.ActualHeight())});
        hover.outline.Offset({origin.X+hit.left+inset,origin.Y+hit.top+inset});
        hover.outline.Size({width,height});
        hover.outline.CornerRadius({roundness,roundness});
        const float reach=homeStyle?72.f:gp::reach+gp::spread;
        hover.reflection.EllipseRadius({reach,reach});
        hover.reflection.EllipseCenter({origin.X+x,origin.Y+y});
        auto color=light ? gp::light : gp::dark;
        color.A=gp::hoverAlpha;
        if (homeStyle) color={153,218,237,253};
        hover.rim.Color(color);
        hover.visual.IsVisible(true);
        arranged=true; offset=origin; painted={x,y};
        return true;
    } catch (...) {ClearPointer();return false;}
}

void Surface::ObserveMenu(winrt::Windows::UI::Xaml::Controls::WebView const& web)
{
    menuChanged.revoke();
    try
    {
        // WebView and Apply run on the same UI thread. Never accept pixels or
        // coordinates from ScriptNotify, which might be raised by another URI.
        menuChanged = web.ScriptNotify(winrt::auto_revoke,
            [wake=changed](auto const&, auto const& args) noexcept {
                try { if (args.Value()==L"DesktopGlass.MenuChanged") *wake=true; }
                catch (...) {}
            });
    }
    catch (winrt::hresult_error const&) {} // Existing refresh also reads geometry.
}

void Surface::Apply(bool enabled, bool lightText, int blur, int tint, int pointerX, int pointerY,
    int menuTint, int menuTransparency, int menuTone, int menuRefraction, int menuBlur, GlassFrameReader const& frames, Viewport viewport, bool newDocument)
{
    if (newDocument || !enabled) ClearPointer();
    if (newDocument)
    {
        wasDirect=direct=false;
        // A completion from the previous document says nothing about this one.
        rim.Reset();
        update = nullptr;
        wasEnabled = false;
        nextRefresh = 0;
    }
    if (!enabled && !wasEnabled && !update) return;
    auto web = view.get();
    if (!web) return;
    if (!newDocument && enabled && (!web.IsLoaded() || !web.XamlRoot() || !web.XamlRoot().IsHostVisible()))
    {
        ClearPointer();
        if (update) update = nullptr;
        rim.Reset();
        nextRefresh = 0;
        return;
    }
    if (update)
    {
        using winrt::Windows::Foundation::AsyncStatus;
        if (update.Status() == AsyncStatus::Started) return;
        auto finished = std::exchange(update, nullptr);
        bool ready = false;
        try
        {
            if (finished.Status() == AsyncStatus::Completed)
            {
                const auto value = finished.GetResults();
                const std::wstring_view reply{value.c_str(), value.size()};
                auto split=reply.find(L'|');
                const auto result=reply.substr(0,split);
                ready = result == L"ready" || result.starts_with(L"menu,");
                rim.Receive(result);
                ReadTarget(ready && enabled && split!=reply.npos ? reply.substr(split+1) : std::wstring_view{},result.starts_with(L"menu,"));
            }
        }
        catch (winrt::hresult_error const&) {}
        if (!ready)
        {
            ClearPointer();
            nextRefresh = 0;
            rim.Reset();
            wasEnabled = true; // A failed removal must also be retried.
        }
    }
    const auto uri = web.Source();
    if (!uri || uri.SchemeName() != L"ms-appx-web" || uri.Host() != L"microsoftwindows.client.cbs")
    {
        ClearPointer();
        rim.Reset();
        nextRefresh = 0;
        return;
    }
    const auto now = GetTickCount64();
    const auto refresh = !wasEnabled || lightText != lastLightText || blur != lastBlur || tint != lastTint ||
        menuTint != lastMenuTint || menuTransparency != lastMenuTransparency || menuTone != lastMenuTone ||
        menuBlur != lastMenuBlur || now >= nextRefresh;
    const bool moved=pointerX!=lastPointerX || pointerY!=lastPointerY;
    const bool released=*changed || !enabled || !glass_optics::GlintRate();
    if (released) {arranged=false;hover.Hide();hit={};}
    const bool hosted=!released && ShowPointer(web,pointerX,pointerY);
    const auto motion=lastRate!=glass_optics::GlintRate() || hosted!=lastHosted || (!hosted && moved);
    const glass_optics::Settings settings{1.f-menuTransparency/100.f, menuRefraction/100.f,
        static_cast<float>(menuBlur),static_cast<unsigned>(menuTint)};
    if (!enabled && !wasEnabled) return;
    if (enabled && !live && !refresh && !motion && !*changed && direct==wasDirect &&
        (direct || !rim.Pending(frames,viewport,settings))) return;

    std::wstring script;
    if (enabled)
    {
        const auto color = tint ? static_cast<unsigned int>(tint) : lightText ? 0x16283Eu : 0x384955u;
        const auto opacity = (tint ? .15 : .075) + blur * .004;
        if (refresh)
        {
            script = stylePage;
            script += L"(" + std::to_wstring(lightText) + L"," + std::to_wstring((color >> 16) & 255) + L"," +
                std::to_wstring((color >> 8) & 255) + L"," + std::to_wstring(color & 255) + L"," +
                std::to_wstring(opacity) + L"," + std::to_wstring(menuTint) + L"," +
                std::to_wstring(menuTransparency) + L"," + std::to_wstring(menuTone) + L"," + GlintStyle() + L"," + std::to_wstring(menuBlur) + L"));";
        }
        if(direct!=wasDirect || (direct && (*changed || refresh))) {
            // The CSS tint and backdrop filter belong to the canvas element.
            // Only release its old pixel content when the live plane takes over.
            if(direct)script+=L"(function(){var c=document.querySelector('canvas.dgRim');if(c)c.getContext('2d').clearRect(0,0,c.width,c.height);})();";
            else rim.Invalidate();
            wasDirect=direct;
        }
        try { if(!direct)script += rim.Paint(frames,viewport,settings,live); }
        catch (winrt::hresult_error const&) { rim.Reset(); }
        if (script.empty() && !motion && !*changed) return;
        script += L"window.__desktopGlassSearch ? window.__desktopGlassSearch.point(" + std::to_wstring(pointerX) + L"," +
            std::to_wstring(pointerY) + L"," + std::to_wstring(glass_optics::GlintRate()) + (hosted ? L",true" : L",false") + L") : 'pending'";
    }
    else
    {
        rim.Reset();
        script = L"(window.__desktopGlassSearch && window.__desktopGlassSearch.dispose()) || 'ready'";
    }
    *changed=false;
    auto arguments = winrt::single_threaded_vector<winrt::hstring>();
    arguments.Append(winrt::hstring(script));
    try { update = web.InvokeScriptAsync(L"eval", arguments); }
    catch (winrt::hresult_error const&)
    {
        rim.Reset();
        nextRefresh = 0;
        return;
    }
    if (enabled && refresh) nextRefresh = now + 900;
    wasEnabled = enabled;
    lastLightText = lightText;
    lastBlur = blur;
    lastTint = tint;
    lastMenuTint = menuTint;
    lastMenuTransparency = menuTransparency;
    lastMenuTone = menuTone;
    lastMenuBlur = menuBlur;
    lastHosted=hosted;
    lastRate = glass_optics::GlintRate();
    lastPointerX = pointerX;
    lastPointerY = pointerY;
}

}
