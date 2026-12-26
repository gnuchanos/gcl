#include "gcl_module.h"
#include "raylib.h"
#include "raymath.h"
#include <math.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

#define VX_CHUNK 16
#define VX_RING 8
#define VX_Y 64
#define VX_TYPES 15
#define VX_MAX_QUADS 30000
#define VX_MAX_EDITS 4096
#define VX_WORLD_LIMIT 1000000
#define VX_CHUNK_LIMIT (VX_WORLD_LIMIT / VX_CHUNK)

typedef struct { int key_x, key_z, valid, dirty, block_count; Mesh mesh, water_mesh; } VxChunk;
typedef struct { int x,y,z,id; } VxEdit;
static VxChunk chunks[VX_RING * VX_RING];
static unsigned char blocks[VX_RING * VX_RING][VX_Y][VX_CHUNK][VX_CHUNK];
static Material material;
static Shader voxel_shader;
static Texture2D atlas_texture;
static char atlas_path[512];
static int initialized;
static int material_ready;
static int shader_ready;
static int block_count;
static int visible_count;
static float daylight=1.0f;
static int daylight_location=-1;
static int camera_location=-1,fog_color_location=-1,fog_start_location=-1,fog_end_location=-1;
static VxEdit edits[VX_MAX_EDITS];
static int edit_count;
static float saved_x=0.5f,saved_y=0.0f,saved_z=0.5f;
static int saved_inventory[8];
static const Color colors[VX_TYPES] = {
    {0,0,0,0}, {255,255,255,255}, {255,255,255,255}, {255,255,255,255},
    {255,255,255,255}, {255,255,255,255}, {255,255,255,190}, {255,255,255,255},
    {255,255,255,255}, {255,255,255,255}, {255,255,255,255}, {255,255,255,255},
    {255,255,255,255}, {255,255,255,255}
};

static const char *voxel_vs =
    "#version 330\n"
    "in vec3 vertexPosition;\n"
    "in vec3 vertexNormal;\n"
    "in vec4 vertexColor;\n"
    "in vec2 vertexTexCoord;\n"
    "uniform mat4 mvp;\n"
    "out vec3 fragPosition;\n"
    "out vec3 fragNormal;\n"
    "out vec4 fragColor;\n"
    "out vec2 fragTexCoord;\n"
    "void main(){ fragPosition=vertexPosition; fragNormal=vertexNormal; "
    "fragColor=vertexColor; fragTexCoord=vertexTexCoord; gl_Position=mvp*vec4(vertexPosition,1.0); }\n";

static const char *voxel_fs =
    "#version 330\n"
    "in vec3 fragPosition; in vec3 fragNormal; in vec4 fragColor; in vec2 fragTexCoord;\n"
    "uniform sampler2D texture0;\n"
    "uniform float daylight;\n"
    "uniform vec3 cameraPosition; uniform vec3 fogColor; uniform float fogStart; uniform float fogEnd;\n"
    "out vec4 finalColor;\n"
    "void main(){\n"
    " float tileId=floor(fragColor.r*255.0+0.5); vec2 tile=vec2(mod(tileId,16.0),floor(tileId/16.0));\n"
    " vec2 atlasUv=(tile+fract(fragTexCoord)*0.96+0.02)/16.0; vec4 texel=texture(texture0,atlasUv); vec3 n=normalize(fragNormal);\n"
    " float sun=max(dot(n,normalize(vec3(-0.48,0.82,-0.31))),0.0);\n"
    " float sky=0.72+0.28*clamp(fragPosition.y/48.0,0.0,1.0);\n"
    " float faceOcclusion=fragColor.g;\n"
    " vec3 light=vec3(0.06,0.08,0.12)+vec3(0.98,0.89,0.70)*sun*daylight;\n"
    " vec3 lit=texel.rgb*light*sky*faceOcclusion; float fog=smoothstep(fogStart,fogEnd,distance(fragPosition,cameraPosition));\n"
    " finalColor=vec4(mix(lit,fogColor,fog),texel.a*(fragColor.a));\n"
    "}\n";

static void ensure_material(void){
    if(material_ready)return;
    material=LoadMaterialDefault();
    if(atlas_path[0])atlas_texture=LoadTexture(atlas_path);
    if(atlas_texture.id)SetTextureFilter(atlas_texture,TEXTURE_FILTER_POINT);
    voxel_shader=LoadShaderFromMemory(voxel_vs,voxel_fs);
    if(voxel_shader.id!=0){
        material.shader=voxel_shader;
        shader_ready=1;
        daylight_location=GetShaderLocation(voxel_shader,"daylight");
        camera_location=GetShaderLocation(voxel_shader,"cameraPosition");
        fog_color_location=GetShaderLocation(voxel_shader,"fogColor");
        fog_start_location=GetShaderLocation(voxel_shader,"fogStart");
        fog_end_location=GetShaderLocation(voxel_shader,"fogEnd");
    }
    if(atlas_texture.id)material.maps[MATERIAL_MAP_DIFFUSE].texture=atlas_texture;
    material_ready=1;
}
static int modp(int a,int b){int r=a%b; return r<0?r+b:r;}
static int floordiv(int a,int b){int q=a/b; return (a<0&&a%b)?q-1:q;}
static int slot(int cx,int cz){return modp(cz,VX_RING)*VX_RING+modp(cx,VX_RING);}
static int biome(int cx,int cz){
    int x=modp(floordiv(cx,2),5),z=modp(floordiv(cz,2),5);
    return modp(x*37+z*53+x*z*7,5);
}
static int vx_int(const char *text,int limit,int *out){
    if(!text||!out)return 0;
    errno=0;char *end=NULL;long v=strtol(text,&end,10);
    if(errno||end==text||*end||v < -limit||v > limit)return 0;
    *out=(int)v;return 1;
}
static int noise_hash(int lattice_x,int lattice_z,int salt){int x=modp(lattice_x,251),z=modp(lattice_z,251),mixed=modp(x*73+z*179+salt*37,1009);return modp(mixed*mixed*29+x*199+z*101+salt*13,1009);}
static float smooth_noise(float x, float z, int scale, int salt) {
    int x0 = (int)floorf(x / scale);
    int z0 = (int)floorf(z / scale);
    float tx = x / scale - x0;
    float tz = z / scale - z0;
    float sx = tx * tx * (3.0f - 2.0f * tx);
    float sz = tz * tz * (3.0f - 2.0f * tz);
    float a = noise_hash(x0, z0, salt) / 504.0f - 1.0f;
    float b = noise_hash(x0 + 1, z0, salt) / 504.0f - 1.0f;
    float c = noise_hash(x0, z0 + 1, salt) / 504.0f - 1.0f;
    float d = noise_hash(x0 + 1, z0 + 1, salt) / 504.0f - 1.0f;
    float near_value = a + (b - a) * sx;
    float far_value = c + (d - c) * sx;

    return near_value + (far_value - near_value) * sz;
}
static int height_at(int x,int z,int b){float n=smooth_noise((float)x,(float)z,128,17),h=smooth_noise((float)x,(float)z,48,43),d=smooth_noise((float)x,(float)z,20,71),mount=smooth_noise((float)x,(float)z,192,83),height=24.0f+n*5.0f+h*4.0f+d*1.5f;if(mount>0.15f)height+=(mount-0.15f)*9.0f;(void)b;if(height<8.0f)height=8.0f;if(height>VX_Y-8)height=VX_Y-8;return (int)height;}
static int id_at(int x,int y,int z){int cx=floordiv(x,VX_CHUNK),cz=floordiv(z,VX_CHUNK),s=slot(cx,cz);if(y<0||y>=VX_Y||!chunks[s].valid||chunks[s].key_x!=cx||chunks[s].key_z!=cz)return 0;return blocks[s][y][modp(z,VX_CHUNK)][modp(x,VX_CHUNK)];}
static void unload_chunk(VxChunk*c){if(c->mesh.vertexCount>0)UnloadMesh(c->mesh);if(c->water_mesh.vertexCount>0)UnloadMesh(c->water_mesh);memset(&c->mesh,0,sizeof(c->mesh));memset(&c->water_mesh,0,sizeof(c->water_mesh));}
static int set_raw(int x,int y,int z,int id){int cx=floordiv(x,VX_CHUNK),cz=floordiv(z,VX_CHUNK),s=slot(cx,cz),old;if(y<0||y>=VX_Y||!chunks[s].valid||chunks[s].key_x!=cx||chunks[s].key_z!=cz)return 0;old=blocks[s][y][modp(z,VX_CHUNK)][modp(x,VX_CHUNK)];if(old==0&&id!=0){chunks[s].block_count++;block_count++;}else if(old!=0&&id==0){chunks[s].block_count--;block_count--;}blocks[s][y][modp(z,VX_CHUNK)][modp(x,VX_CHUNK)]=(unsigned char)id;chunks[s].dirty=1;return old;}
static void remember_edit(int x,int y,int z,int id){int i;for(i=0;i<edit_count;i++)if(edits[i].x==x&&edits[i].y==y&&edits[i].z==z){edits[i].id=id;return;}if(edit_count<VX_MAX_EDITS){edits[edit_count].x=x;edits[edit_count].y=y;edits[edit_count].z=z;edits[edit_count].id=id;edit_count++;}}
static float vein_rand(int cx,int cz,int attempt,int stream,int salt){return noise_hash(cx*17+attempt*31+stream*7,cz*19+attempt*11+stream*13,salt+attempt*97+stream*59)/1008.0f;}
static void place_veins(int cx,int cz,int id,int attempts,int size,int min_y,int max_y,int salt,int triangular){int attempt,step,dx,dy,dz;for(attempt=0;attempt<attempts;attempt++){float rx=vein_rand(cx,cz,attempt,0,salt),rz=vein_rand(cx,cz,attempt,1,salt),ry=vein_rand(cx,cz,attempt,2,salt),angle=vein_rand(cx,cz,attempt,3,salt)*6.2831853f,yroll=vein_rand(cx,cz,attempt,4,salt);float sx=cx*VX_CHUNK+3.0f+rx*10.0f,sz=cz*VX_CHUNK+3.0f+rz*10.0f;int sy;if(triangular)sy=min_y+(int)((ry+yroll)*0.5f*(max_y-min_y));else sy=min_y+(int)(ry*(max_y-min_y+1));if(sy>max_y)sy=max_y;for(step=0;step<size;step++){float t=size>1?(float)step/(float)(size-1):0.5f,center_x=sx+sinf(angle)*((float)step-(float)(size-1)*0.5f)*0.27f,center_z=sz+cosf(angle)*((float)step-(float)(size-1)*0.5f)*0.27f,center_y=(float)sy+(vein_rand(cx,cz,attempt,5,salt)-vein_rand(cx,cz,attempt,6,salt))*(t-0.5f)*2.0f,radius=0.65f+sinf(t*3.14159265f)*0.72f;int bx=(int)floorf(center_x),by=(int)floorf(center_y),bz=(int)floorf(center_z);for(dx=-2;dx<=2;dx++)for(dy=-1;dy<=1;dy++)for(dz=-2;dz<=2;dz++){float ox=(float)(bx+dx)-center_x,oy=(float)(by+dy)-center_y,oz=(float)(bz+dz)-center_z,shape=(ox*ox+oz*oz)/(radius*radius)+(oy*oy)/(0.85f*0.85f);if(shape<=1.0f&&by+dy>=min_y&&by+dy<=max_y&&id_at(bx+dx,by+dy,bz+dz)==3)set_raw(bx+dx,by+dy,bz+dz,id);}}}}
static int load_chunk(int cx,int cz){int s=slot(cx,cz),b=biome(cx,cz),x,z,y,h,top,id,tx,tz,th,nx,nz,ns;float cave_field,cave_y;if(chunks[s].valid&&chunks[s].key_x==cx&&chunks[s].key_z==cz)return 0;unload_chunk(&chunks[s]);block_count-=chunks[s].block_count;memset(blocks[s],0,sizeof(blocks[s]));chunks[s].key_x=cx;chunks[s].key_z=cz;chunks[s].valid=1;chunks[s].dirty=1;chunks[s].block_count=0;
 for(x=cx*VX_CHUNK;x<cx*VX_CHUNK+VX_CHUNK;x++)for(z=cz*VX_CHUNK;z<cz*VX_CHUNK+VX_CHUNK;z++){h=height_at(x,z,b);top=b==1?6:(b==3?3:1);for(y=0;y<=h;y++){id=0;if(y==0)id=8;else if(y<h-3){id=3;cave_field=smooth_noise((float)x,(float)z,18,107);cave_y=8.0f+smooth_noise((float)x,(float)z,24,149)*4.0f;if(y>4&&y<h-7&&cave_field>0.31f&&fabsf((float)y-cave_y)<1.35f)id=0;}else if(y<h)id=2;else id=top;if(id)set_raw(x,y,z,id);}for(y=h+1;y<=16;y++)set_raw(x,y,z,7);}
 place_veins(cx,cz,9,20,17,1,VX_Y-1,211,0);
 place_veins(cx,cz,10,20,9,1,32,307,0);
 place_veins(cx,cz,11,2,9,1,16,401,0);
 place_veins(cx,cz,12,1,8,1,8,607,0);
 if((b==2||b==4)&&modp(cx*19+cz*23,3)==0){tx=cx*VX_CHUNK+4+modp(cx*7+cz*3,8);tz=cz*VX_CHUNK+4+modp(cx*5+cz*11,8);th=height_at(tx,tz,b);for(y=th+1;y<=th+4;y++)set_raw(tx,y,tz,4);for(x=tx-2;x<=tx+2;x++)for(z=tz-2;z<=tz+2;z++)for(y=th+3;y<=th+5;y++)if(x>=cx*VX_CHUNK&&x<cx*VX_CHUNK+VX_CHUNK&&z>=cz*VX_CHUNK&&z<cz*VX_CHUNK+VX_CHUNK&&y<VX_Y&&(x!=tx||z!=tz||y>th+4))set_raw(x,y,z,5);}
 for(id=0;id<edit_count;id++)if(floordiv(edits[id].x,VX_CHUNK)==cx&&floordiv(edits[id].z,VX_CHUNK)==cz)set_raw(edits[id].x,edits[id].y,edits[id].z,edits[id].id);
 chunks[s].dirty=1;for(nx=cx-1;nx<=cx+1;nx+=2){ns=slot(nx,cz);if(chunks[ns].valid&&chunks[ns].key_x==nx&&chunks[ns].key_z==cz)chunks[ns].dirty=1;}for(nz=cz-1;nz<=cz+1;nz+=2){ns=slot(cx,nz);if(chunks[ns].valid&&chunks[ns].key_x==cx&&chunks[ns].key_z==nz)chunks[ns].dirty=1;}return 1;
}
static int ensure(int cx,int cz){int x,z,count=0;for(z=cz-4;z<=cz+3;z++)for(x=cx-4;x<=cx+3;x++)count+=load_chunk(x,z);return count;}

static int block_tile(int id,int axis,int sign);
/* Greedy merge coplanar faces with equal block IDs into one quad. */
static int build_mesh(VxChunk*c,int water){Mesh *target=water?&c->water_mesh:&c->mesh;int *mask=(int*)malloc(sizeof(int)*VX_Y*VX_CHUNK*VX_CHUNK);int maxv=VX_MAX_QUADS*4;float *v=(float*)malloc(sizeof(float)*maxv*3);float *n=(float*)malloc(sizeof(float)*maxv*3);float *uv=(float*)malloc((size_t)maxv*2*sizeof(float));unsigned char *co=(unsigned char*)malloc((size_t)maxv*4);unsigned short *ix=(unsigned short*)malloc((size_t)VX_MAX_QUADS*6);int q=0,axis,d,sign,a,b,id,run,i,j,k,base; if(!mask||!v||!n||!uv||!co||!ix){free(mask);free(v);free(n);free(uv);free(co);free(ix);return 0;}
 /* A 16-bit index supports at most 16383 quads; cap this chunk well below it. */
 for(axis=0;axis<3&&q<15000;axis++){for(d=0;d< (axis==1?VX_Y:VX_CHUNK);d++)for(sign=-1;sign<=1;sign+=2){int width=VX_CHUNK,height=axis==1?VX_CHUNK:VX_Y;int m=0;
   for(j=0;j<height;j++)for(i=0;i<width;i++){int wx,wz,wy,neighbor; if(axis==0){wx=c->key_x*VX_CHUNK+d;wy=j;wz=c->key_z*VX_CHUNK+i;}else if(axis==2){wx=c->key_x*VX_CHUNK+i;wy=j;wz=c->key_z*VX_CHUNK+d;}else{wx=c->key_x*VX_CHUNK+i;wy=d;wz=c->key_z*VX_CHUNK+j;} id=id_at(wx,wy,wz);neighbor=axis==0?id_at(wx+sign,wy,wz):(axis==1?id_at(wx,wy+sign,wz):id_at(wx,wy,wz+sign));mask[m++]=(id&&((id==7)==water)&&!(axis==1&&d==0&&sign<0)&&(water?(!neighbor):(!neighbor||neighbor==7)))?id:0;}
   for(j=0;j<height;j++)for(i=0;i<width;){id=mask[j*width+i];if(!id){i++;continue;}run=1;while(i+run<width&&mask[j*width+i+run]==id)run++;int hh=1,ok=1;while(j+hh<height&&ok){for(k=0;k<run;k++)if(mask[(j+hh)*width+i+k]!=id){ok=0;break;}if(ok)hh++;}if(q>=15000)break;
    float p[4][3];float X=c->key_x*VX_CHUNK,Z=c->key_z*VX_CHUNK,Y=0;if(axis==0){X+=d+(sign>0?1:0);Y=j;Z+=i;p[0][0]=X;p[0][1]=Y;p[0][2]=Z;p[1][0]=X;p[1][1]=Y+hh;p[1][2]=Z;p[2][0]=X;p[2][1]=Y+hh;p[2][2]=Z+run;p[3][0]=X;p[3][1]=Y;p[3][2]=Z+run;}else if(axis==1){Y=d+(sign>0?1:0);X+=i;Z+=j;p[0][0]=X;p[0][1]=Y;p[0][2]=Z;p[1][0]=X+run;p[1][1]=Y;p[1][2]=Z;p[2][0]=X+run;p[2][1]=Y;p[2][2]=Z+hh;p[3][0]=X;p[3][1]=Y;p[3][2]=Z+hh;}else{Z+=d+(sign>0?1:0);X+=i;Y=j;p[0][0]=X;p[0][1]=Y;p[0][2]=Z;p[1][0]=X+run;p[1][1]=Y;p[1][2]=Z;p[2][0]=X+run;p[2][1]=Y+hh;p[2][2]=Z;p[3][0]=X;p[3][1]=Y+hh;p[3][2]=Z;}
    {int tile=block_tile(id,axis,sign);unsigned char face_light=(unsigned char)(axis==1?(sign>0?255:128):(axis==2?204:153));float tu[4],tv[4];if(axis==0){tu[0]=tu[1]=0;tu[2]=tu[3]=(float)run;tv[0]=tv[3]=0;tv[1]=tv[2]=(float)hh;}else{tu[0]=tu[3]=0;tu[1]=tu[2]=(float)run;tv[0]=tv[1]=0;tv[2]=tv[3]=(float)hh;}base=q*4;for(k=0;k<4;k++){v[(base+k)*3]=p[k][0];v[(base+k)*3+1]=p[k][1];v[(base+k)*3+2]=p[k][2];n[(base+k)*3]=n[(base+k)*3+1]=n[(base+k)*3+2]=0;n[(base+k)*3+axis]=sign;uv[(base+k)*2]=tu[k];uv[(base+k)*2+1]=tv[k];co[(base+k)*4]=(unsigned char)tile;co[(base+k)*4+1]=face_light;co[(base+k)*4+2]=255;co[(base+k)*4+3]=colors[id].a;}int reverse = (axis == 1 ? sign > 0 : sign < 0);if(reverse){ix[q*6]=base;ix[q*6+1]=base+2;ix[q*6+2]=base+1;ix[q*6+3]=base;ix[q*6+4]=base+3;ix[q*6+5]=base+2;}else{ix[q*6]=base;ix[q*6+1]=base+1;ix[q*6+2]=base+2;ix[q*6+3]=base;ix[q*6+4]=base+2;ix[q*6+5]=base+3;}q++;}for(a=0;a<hh;a++)for(b=0;b<run;b++)mask[(j+a)*width+i+b]=0;i+=run;
   }
  }
 }
 if(target->vertexCount>0) UnloadMesh(*target);
 memset(target,0,sizeof(*target));
 if(q){
  target->vertexCount=q*4;target->triangleCount=q*2;
  target->vertices=v;target->normals=n;target->texcoords=uv;target->colors=co;target->indices=ix;
  UploadMesh(target,0);v=NULL;n=NULL;uv=NULL;co=NULL;ix=NULL;
 }
 if(!water)c->dirty=0;
 free(mask);free(v);free(n);free(uv);free(co);free(ix);return q;
}
static double fn_warmup(int argc,const char**argv){int cx=0,cz=0,r=40,x,z,count=0;
 if((argc>0&&(!argv||!vx_int(argv[0],VX_CHUNK_LIMIT,&cx)))||
    (argc>1&&!vx_int(argv[1],VX_CHUNK_LIMIT,&cz))||
    (argc>2&&(!vx_int(argv[2],64,&r)||r<1)))return 0;
 float px=cx*VX_CHUNK+VX_CHUNK*0.5f,pz=cz*VX_CHUNK+VX_CHUNK*0.5f,limit=(float)(r+VX_CHUNK*0.5f)*(r+VX_CHUNK*0.5f);for(z=cz-4;z<=cz+3;z++)for(x=cx-4;x<=cx+3;x++){VxChunk*c=&chunks[slot(x,z)];float dx=x*VX_CHUNK+VX_CHUNK*0.5f-px,dz=z*VX_CHUNK+VX_CHUNK*0.5f-pz;if(c->valid&&c->key_x==x&&c->key_z==z&&dx*dx+dz*dz<=limit&&c->dirty){count+=build_mesh(c,0);count+=build_mesh(c,1);}}return count;}
static int block_tile(int id,int axis,int sign){switch(id){case 1:return axis==1?(sign>0?0:2):3;case 2:return 2;case 3:return 1;case 4:return axis==1?21:20;case 5:return 52;case 6:return 18;case 7:return 14;case 8:return 17;case 9:return 34;case 10:return 33;case 11:return 32;case 12:return 50;case 13:return 4;case 14:return 16;default:return 1;}}
static double fn_init(int argc,const char**argv){if(argc>0&&argv[0]){strncpy(atlas_path,argv[0],sizeof(atlas_path)-1);atlas_path[sizeof(atlas_path)-1]=0;}if(initialized)return 1;memset(chunks,0,sizeof(chunks));memset(saved_inventory,0,sizeof(saved_inventory));block_count=0;edit_count=0;saved_x=0.5f;saved_y=0;saved_z=0.5f;initialized=1;ensure(0,0);return 1;}
static double fn_ensure(int argc,const char**argv){int x,z;if(argc<2||!argv||!vx_int(argv[0],VX_CHUNK_LIMIT,&x)||!vx_int(argv[1],VX_CHUNK_LIMIT,&z))return 0;return ensure(x,z);}
static double fn_set(int argc,const char**argv){if(argc>=4){int x,y,z,id,old;if(!argv||!vx_int(argv[0],VX_WORLD_LIMIT,&x)||!vx_int(argv[1],VX_Y-1,&y)||!vx_int(argv[2],VX_WORLD_LIMIT,&z)||!vx_int(argv[3],VX_TYPES-1,&id)||y<0||id<0)return 0;old=set_raw(x,y,z,id);if(old!=id)remember_edit(x,y,z,id);if(modp(x,VX_CHUNK)==0||modp(x,VX_CHUNK)==VX_CHUNK-1||modp(z,VX_CHUNK)==0||modp(z,VX_CHUNK)==VX_CHUNK-1){int cx=floordiv(x,VX_CHUNK),cz=floordiv(z,VX_CHUNK);int neighbors[4][3]={{x-1,y,z},{x+1,y,z},{x,y,z-1},{x,y,z+1}};int i;for(i=0;i<4;i++)if(floordiv(neighbors[i][0],VX_CHUNK)!=cx||floordiv(neighbors[i][2],VX_CHUNK)!=cz){int ns=slot(floordiv(neighbors[i][0],VX_CHUNK),floordiv(neighbors[i][2],VX_CHUNK));if(chunks[ns].valid)chunks[ns].dirty=1;}}return old;}return 0;}
static double fn_get(int argc,const char**argv){int x,y,z;if(argc<3||!argv||!vx_int(argv[0],VX_WORLD_LIMIT,&x)||!vx_int(argv[1],VX_Y-1,&y)||!vx_int(argv[2],VX_WORLD_LIMIT,&z))return 0;return id_at(x,y,z);}
static double fn_ground(int argc,const char**argv){int x,z,y;if(argc<2||!argv)return 0;
 double fx=atof(argv[0]),fz=atof(argv[1]);
 if(!isfinite(fx)||!isfinite(fz)||fabs(fx)>VX_WORLD_LIMIT||fabs(fz)>VX_WORLD_LIMIT)return 0;
 x=(int)floor(fx);z=(int)floor(fz);for(y=VX_Y-1;y>=0;y--){int id=id_at(x,y,z);if(id&&id!=7)return y+1;}return 0;}
static double fn_biome(int argc,const char**argv){int x,z;if(argc<2||!argv||!vx_int(argv[0],VX_CHUNK_LIMIT,&x)||!vx_int(argv[1],VX_CHUNK_LIMIT,&z))return 0;return biome(x,z);}
static double fn_blocks(int argc,const char**argv){(void)argc;(void)argv;return block_count;}
static double fn_visible(int argc,const char**argv){(void)argc;(void)argv;return visible_count;}
static double fn_draw(int argc,const char**argv){visible_count=0;int cx=0,cz=0,r=28,x,z,draw=0,pass;
 if((argc>0&&(!argv||!vx_int(argv[0],VX_CHUNK_LIMIT,&cx)))||
    (argc>1&&!vx_int(argv[1],VX_CHUNK_LIMIT,&cz))||
    (argc>2&&(!vx_int(argv[2],64,&r)||r<1)))return 0;
 float px=cx*VX_CHUNK+VX_CHUNK*0.5f,pz=cz*VX_CHUNK+VX_CHUNK*0.5f,camera_x=argc>3?(float)atof(argv[3]):px+0.5f,camera_y=argc>4?(float)atof(argv[4]):32.0f,camera_z=argc>5?(float)atof(argv[5]):pz+0.5f,fog_start=(float)r*0.72f,fog_end=(float)r,rs=(float)(r+VX_CHUNK*0.5f)*(r+VX_CHUNK*0.5f);Vector3 camera={camera_x,camera_y,camera_z},fog={(0.06f+0.38f*daylight),(0.08f+0.58f*daylight),(0.18f+0.63f*daylight)};ensure_material();if(shader_ready){if(daylight_location>=0)SetShaderValue(voxel_shader,daylight_location,&daylight,SHADER_UNIFORM_FLOAT);if(camera_location>=0)SetShaderValue(voxel_shader,camera_location,&camera,SHADER_UNIFORM_VEC3);if(fog_color_location>=0)SetShaderValue(voxel_shader,fog_color_location,&fog,SHADER_UNIFORM_VEC3);if(fog_start_location>=0)SetShaderValue(voxel_shader,fog_start_location,&fog_start,SHADER_UNIFORM_FLOAT);if(fog_end_location>=0)SetShaderValue(voxel_shader,fog_end_location,&fog_end,SHADER_UNIFORM_FLOAT);}for(z=cz-4;z<=cz+3;z++)for(x=cx-4;x<=cx+3;x++){VxChunk*c=&chunks[slot(x,z)];if(!c->valid||c->key_x!=x||c->key_z!=z)continue;float dx=x*VX_CHUNK+VX_CHUNK*0.5f-px,dz=z*VX_CHUNK+VX_CHUNK*0.5f-pz;if(dx*dx+dz*dz>rs)continue;visible_count++;if(c->dirty){build_mesh(c,0);build_mesh(c,1);}}for(pass=0;pass<2;pass++){if(pass==1)BeginBlendMode(BLEND_ALPHA);for(z=cz-4;z<=cz+3;z++)for(x=cx-4;x<=cx+3;x++){VxChunk*c=&chunks[slot(x,z)];if(!c->valid||c->key_x!=x||c->key_z!=z)continue;float dx=x*VX_CHUNK+VX_CHUNK*0.5f-px,dz=z*VX_CHUNK+VX_CHUNK*0.5f-pz;if(dx*dx+dz*dz>rs)continue;Mesh*m=pass?&c->water_mesh:&c->mesh;if(m->vertexCount>0){DrawMesh(*m,material,MatrixIdentity());if(!pass)draw+=m->triangleCount/2;}}if(pass==1)EndBlendMode();}return draw;}
static double fn_setdaylight(int argc,const char**argv){if(argc>0){daylight=(float)atof(argv[0]);if(daylight<0.08f)daylight=0.08f;if(daylight>1.0f)daylight=1.0f;}return daylight;}
static int icon_tile(int id){switch(id){case 1:return 0;case 2:return 2;case 3:return 1;case 4:return 20;case 5:return 52;case 6:return 18;case 7:return 14;case 8:return 17;case 9:return 34;case 10:return 33;case 11:return 32;case 12:return 50;case 13:return 4;case 14:return 16;default:return 1;}}
static double fn_drawicon(int argc,const char**argv){int tile;float x,y,size;Rectangle src,dst;Vector2 origin={0,0};if(argc<4)return 0;ensure_material();if(!atlas_texture.id)return 0;tile=icon_tile(atoi(argv[0]));x=(float)atof(argv[1]);y=(float)atof(argv[2]);size=(float)atof(argv[3]);src=(Rectangle){(float)(tile%16)*16.0f,(float)(tile/16)*16.0f,16.0f,16.0f};dst=(Rectangle){x,y,size,size};DrawTexturePro(atlas_texture,src,dst,origin,0.0f,WHITE);return 1;}

static FILE *open_temp_exclusive(const char *path) {
#ifdef _WIN32
    HANDLE handle = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        errno = (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
            ? EEXIST : EIO;
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_WRONLY);
    if (fd < 0) {
        CloseHandle(handle);
        return NULL;
    }
    FILE *file = _fdopen(fd, "wb");
    if (!file) _close(fd);
    return file;
#else
    return fopen(path, "wbx");
#endif
}

/* Write a complete temporary file before replacing the previous save. */
static double fn_saveworld(int argc,const char**argv){
    if(argc<11||!argv||!argv[0])return 0;
    float pos[3];int32_t inv[7],count=edit_count;
    for(int i=0;i<3;i++){
        char *end=NULL;errno=0;double v=strtod(argv[i+1],&end);
        if(errno||end==argv[i+1]||*end||!isfinite(v)||fabs(v)>VX_WORLD_LIMIT)return 0;
        pos[i]=(float)v;
    }
    for(int i=0;i<7;i++){int v;if(!vx_int(argv[i+4],INT_MAX,&v)||v<0)return 0;inv[i]=v;}
    char temp[4096];FILE*f=NULL;
    for(unsigned i=0;i<100;i++){
        int n=snprintf(temp,sizeof(temp),"%s.tmp.%u",argv[0],i);
        if(n<0||(size_t)n>=sizeof(temp))return 0;
        f=open_temp_exclusive(temp);if(f)break;
        if(errno!=EEXIST)return 0;
    }
    if(!f)return 0;
    const char magic[8]={'G','C','L','I','N','D','V','3'};
    int ok=fwrite(magic,1,8,f)==8&&fwrite(&count,sizeof(count),1,f)==1&&
        fwrite(pos,sizeof(float),3,f)==3&&fwrite(inv,sizeof(inv),1,f)==1;
    for(int i=0;ok&&i<edit_count;i++){
        int32_t v[4]={edits[i].x,edits[i].y,edits[i].z,edits[i].id};
        ok=fwrite(v,sizeof(v),1,f)==1;
    }
    if(fflush(f)!=0)ok=0;
    if(fclose(f)!=0)ok=0;
    if(ok){
#ifdef _WIN32
        ok=MoveFileExA(temp,argv[0],MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
        ok=rename(temp,argv[0])==0;
#endif
    }
    if(!ok){remove(temp);return 0;}
    saved_x=pos[0];saved_y=pos[1];saved_z=pos[2];
    return count;
}

/* Parse and validate the entire file before changing the current world. */
static double fn_loadworld(int argc,const char**argv){
    if(argc<1||!argv||!argv[0])return 0;
    FILE*f=fopen(argv[0],"rb");if(!f)return 0;
    char magic[8];int32_t count,inv[7];float pos[3];
    VxEdit incoming[VX_MAX_EDITS];
    int ok=fread(magic,1,8,f)==8&&!memcmp(magic,"GCLINDV3",8)&&
        fread(&count,sizeof(count),1,f)==1&&count>=0&&count<=VX_MAX_EDITS&&
        fread(pos,sizeof(float),3,f)==3&&fread(inv,sizeof(inv),1,f)==1;
    for(int i=0;ok&&i<3;i++)if(!isfinite(pos[i])||fabsf(pos[i])>VX_WORLD_LIMIT)ok=0;
    for(int i=0;ok&&i<count;i++){
        int32_t v[4];
        if(fread(v,sizeof(v),1,f)!=1||v[0]<-VX_WORLD_LIMIT||v[0]>VX_WORLD_LIMIT||
           v[1]<0||v[1]>=VX_Y||v[2]<-VX_WORLD_LIMIT||v[2]>VX_WORLD_LIMIT||
           v[3]<0||v[3]>=VX_TYPES){ok=0;break;}
        incoming[i]=(VxEdit){v[0],v[1],v[2],v[3]};
    }
    if(ferror(f))ok=0;
    fclose(f);if(!ok)return 0;
    int keys[VX_RING*VX_RING][2],key_count=0;
    for(int i=0;i<VX_RING*VX_RING;i++){
        if(chunks[i].valid){keys[key_count][0]=chunks[i].key_x;keys[key_count++][1]=chunks[i].key_z;}
        unload_chunk(&chunks[i]);
    }
    memset(chunks,0,sizeof(chunks));block_count=0;
    edit_count=count;memcpy(edits,incoming,(size_t)count*sizeof(VxEdit));
    saved_x=pos[0];saved_y=pos[1];saved_z=pos[2];
    for(int i=0;i<7;i++)saved_inventory[i+1]=inv[i];
    for(int i=0;i<key_count;i++)load_chunk(keys[i][0],keys[i][1]);
    return count;
}
static double fn_savedx(int argc,const char**argv){(void)argc;(void)argv;return saved_x;}
static double fn_savedy(int argc,const char**argv){(void)argc;(void)argv;return saved_y;}
static double fn_savedz(int argc,const char**argv){(void)argc;(void)argv;return saved_z;}
static double fn_inventorycount(int argc,const char**argv){int id=argc>0?atoi(argv[0]):0;return id>=1&&id<=7?saved_inventory[id]:0;}
static double fn_close(int argc,const char**argv){int i;(void)argc;(void)argv;for(i=0;i<VX_RING*VX_RING;i++)unload_chunk(&chunks[i]);if(material_ready)UnloadMaterial(material);memset(&atlas_texture,0,sizeof(atlas_texture));initialized=0;material_ready=0;shader_ready=0;block_count=0;return 1;}
#define E(n,s) {s,fn_##n}
static const GclNativeEntry entries[]={E(init,"Init"),E(ensure,"EnsureAround"),E(warmup,"WarmupMeshes"),E(set,"SetBlock"),E(draw,"DrawMeshes"),E(close,"Close"),E(get,"GetBlock"),E(ground,"GroundHeight"),E(biome,"BiomeAt"),E(blocks,"BlockCount"),E(visible,"VisibleChunks"),E(setdaylight,"SetDaylight"),E(saveworld,"SaveWorld"),E(loadworld,"LoadWorld"),E(savedx,"SavedX"),E(savedy,"SavedY"),E(savedz,"SavedZ"),E(inventorycount,"InventoryCount"),E(drawicon,"DrawBlockIcon")};
GCL_EXPORT const GclNativeEntry *gcl_voxel_get_functions(int *count){*count=(int)(sizeof(entries)/sizeof(entries[0]));return entries;}
