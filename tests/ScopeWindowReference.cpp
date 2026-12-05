#include "model/ScopeWindow.h"
#include "model/AttachmentPlacement.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>

namespace tacz::model::scope::reference {
namespace {
constexpr double epsilon=1e-10;
double cross(glm::dvec2 a,glm::dvec2 b) { return a.x*b.y-a.y*b.x; }
double area(Polygon const& p) {
    double a=0;
    for (size_t i=0;i<p.size();++i) a+=cross(p[i],p[(i+1)%p.size()]);
    return a*.5;
}
Polygon clean(Polygon p) {
    Polygon out;
    for (auto v:p) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return {};
        if (out.empty() || glm::length(v-out.back())>epsilon) out.push_back(v);
    }
    if (out.size()>1 && glm::length(out.front()-out.back())<=epsilon) out.pop_back();
    if (out.size()<3 || std::abs(area(out))<=epsilon) return {};
    if (area(out)<0) std::reverse(out.begin(),out.end());
    return out;
}
struct Point { Vertex v; glm::dvec4 clip; };
using Face=std::vector<Point>;
Point mix(Point const& a,Point const& b,double t) {
    return {{glm::vec3(glm::mix(glm::dvec3(a.v.pos),glm::dvec3(b.v.pos),t)),
        glm::vec2(glm::mix(glm::dvec2(a.v.uv),glm::dvec2(b.v.uv),t)),
        glm::vec3(glm::mix(glm::dvec3(a.v.normal),glm::dvec3(b.v.normal),t))},glm::mix(a.clip,b.clip,t)};
}
template<class Distance> Face half(Face const& p,Distance distance) {
    Face out;
    if (p.empty()) return out;
    auto a=p.back(); auto da=distance(a.clip);
    for (auto const& b:p) {
        auto db=distance(b.clip);
        if ((da>=0)!=(db>=0)) out.push_back(mix(a,b,std::clamp(da/(da-db),0.,1.)));
        if (db>=0) out.push_back(b);
        a=b; da=db;
    }
    return out;
}
Face near(Face p) {
    p=half(p,[](auto c) { return c.w-1e-6; });
    p=half(p,[](auto c) { return c.z; });
    return half(p,[](auto c) { return c.w-c.z; });
}
glm::dvec3 line(glm::dvec2 a,glm::dvec2 b) {
    return {a.y-b.y,b.x-a.x,cross(a,b)};
}
Face edge(Face const& p,glm::dvec3 l,bool inside) {
    return half(p,[&](auto c) { return (l.x*c.x+l.y*c.y+l.z*c.w)*(inside ? 1. : -1.); });
}
Polygon projected(Face const& p) {
    Polygon out;
    for (auto const& v:p) out.emplace_back(v.clip.x/v.clip.w,v.clip.y/v.clip.w);
    return clean(std::move(out));
}
bool overlap(Polygon const& a,Polygon const& b) {
    if (a.empty() || b.empty()) return false;
    auto bounds=[](Polygon const& p) {
        glm::dvec2 lo=p[0],hi=lo;
        for (auto v:p) { lo=glm::min(lo,v); hi=glm::max(hi,v); }
        return std::pair{lo,hi};
    };
    auto [al,ah]=bounds(a); auto [bl,bh]=bounds(b);
    return al.x<bh.x && bl.x<ah.x && al.y<bh.y && bl.y<ah.y;
}
void emit(Face const& p,std::vector<Vertex>& out) {
    if (p.size()<3) return;
    for (size_t i=1;i+1<p.size();++i) {
        auto a=p[0].v,b=p[i].v,c=p[i+1].v;
        auto n=glm::cross(b.pos-a.pos,c.pos-a.pos);
        if (glm::dot(n,n)<1e-20f || projected({p[0],p[i],p[i+1]}).empty()) continue;
        out.insert(out.end(),{a,b,c,c});
    }
}
Face face(std::span<Vertex const> q,glm::mat4 const& m) {
    Face p;
    for (auto const& v:q) {
        auto c=glm::dmat4(m)*glm::dvec4(v.pos,1);
        for (int i=0;i<4;++i) if (!std::isfinite(c[i])) return {};
        p.push_back({v,c});
    }
    return p;
}
}
Polygon intersect(Polygon subject,Polygon const& convex) {
    subject=clean(std::move(subject)); auto mask=clean(convex);
    if (mask.empty()) return {};
    for (size_t i=0;i<mask.size() && !subject.empty();++i) {
        auto l=line(mask[i],mask[(i+1)%mask.size()]); Polygon out;
        auto a=subject.back(); double da=glm::dot(l,glm::dvec3(a,1));
        for (auto b:subject) {
            double db=glm::dot(l,glm::dvec3(b,1));
            if ((da>=0)!=(db>=0)) out.push_back(glm::mix(a,b,da/(da-db)));
            if (db>=0) out.push_back(b);
            a=b; da=db;
        }
        subject=clean(std::move(out));
    }
    return subject;
}
Window difference(Polygon subject,Polygon const& convex) {
    subject=clean(std::move(subject)); auto mask=clean(convex);
    if (subject.empty()) return {};
    if (mask.empty()) return {subject};
    Window out;
    for (size_t i=0;i<mask.size() && !subject.empty();++i) {
        auto a=mask[i],b=mask[(i+1)%mask.size()];
        // A large half-plane polygon would lose precision: split the subject itself.
        auto split=[&](bool inside) {
            Polygon result; auto l=line(a,b)*(inside ? 1. : -1.);
            auto v=subject.back(); double dv=glm::dot(l,glm::dvec3(v,1));
            for (auto w:subject) {
                double dw=glm::dot(l,glm::dvec3(w,1));
                if ((dv>=0)!=(dw>=0)) result.push_back(glm::mix(v,w,dv/(dv-dw)));
                if (dw>=0) result.push_back(w);
                v=w; dv=dw;
            }
            return clean(std::move(result));
        };
        auto outside=split(false),inside=split(true);
        if (!outside.empty()) out.push_back(std::move(outside));
        subject=std::move(inside);
    }
    return out;
}
Window projectQuads(std::span<Vertex const> quads,glm::mat4 const& m) {
    Window out;
    for (size_t i=0;i+4<=quads.size();i+=4) {
        auto p=projected(near(face(quads.subspan(i,4),m)));
        if (!p.empty()) out.push_back(std::move(p));
    }
    return out;
}
Polygon eyeBox(glm::vec3 origin,glm::mat4 const& projection,float p) {
    if (!std::isfinite(p) || p<=0) return {};
    double radius=80*std::clamp(p,0.f,1.f); Polygon out;
    for (int j=0;j<90;++j) {
        double a=j*2*std::numbers::pi/90;
        auto c=glm::dmat4(projection)*glm::dvec4(origin.x*16*90+std::cos(a)*radius,
            origin.y*16*90+std::sin(a)*radius,-90,1);
        if (c.w<=1e-6 || !std::isfinite(c.w)) return {};
        out.emplace_back(c.x/c.w,c.y/c.w);
    }
    return clean(std::move(out));
}
Window intersect(Window const& w,Polygon const& convex) {
    Window out;
    for (auto const& p:w) {
        auto q=intersect(p,convex);
        if (!q.empty()) out.push_back(std::move(q));
    }
    return out;
}
Cut subtract(std::span<Vertex const> quads,glm::mat4 const& m,Window const& window) {
    Cut result;
    for (size_t q=0;q+4<=quads.size();q+=4) for (auto indices:{std::array<size_t,3>{0,1,2},{0,2,3}}) {
        ++result.stats.triangles;
        std::array<Vertex,3> triangle{quads[q+indices[0]],quads[q+indices[1]],quads[q+indices[2]]};
        auto source=face(triangle,m),p=near(source); auto projectedSource=projected(p);
        bool affected=p.size()!=3;
        if (!affected && source.size()==3) for (size_t i=0;i<3;++i) affected|=p[i].clip!=source[i].clip;
        std::vector<Face> pending;
        if (!projectedSource.empty()) pending.push_back(std::move(p));
        for (auto const& mask:window) {
            std::vector<Face> next;
            for (auto const& f:pending) {
                auto fp=projected(f);
                if (!overlap(fp,mask) || intersect(fp,mask).empty()) { next.push_back(f); continue; }
                affected=true;
                auto inside=f;
                for (size_t e=0;e<mask.size() && !inside.empty();++e) {
                    auto l=line(mask[e],mask[(e+1)%mask.size()]);
                    auto outside=edge(inside,l,false);
                    if (!projected(outside).empty()) next.push_back(std::move(outside));
                    inside=edge(inside,l,true);
                }
            }
            pending=std::move(next);
            if (pending.empty()) break;
        }
        affected|=pending.empty();
        result.affected.push_back(affected);
        if (affected) ++result.stats.intersecting;
        auto& output=affected ? result.clipped : result.untouched;
        for (auto const& f:pending) emit(f,output);
    }
    result.stats.output=(result.untouched.size()+result.clipped.size())/4;
    return result;
}
} // namespace tacz::model::scope::reference
